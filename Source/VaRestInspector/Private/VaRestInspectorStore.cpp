// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestInspectorStore.h"
#include "VaRestInspectorService.h"
#include "VaRestInspectorLinks.h"
#include "VaRestInspectorPhases.h"
#include "VaRestInspectorSnapshot.h"

#include "CoreGlobals.h"
#include "HAL/UnrealMemory.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/ScopeExit.h"
#include "Templates/TypeHash.h"
#include "Templates/AlignmentTemplates.h"
#include "VaRestClock.h"

#include <limits>

#if VAREST_WITH_INSPECTOR
namespace VaRest::Inspector::Private
{
namespace
{
void Increment(uint64& Value)
{
	if (Value != MAX_uint64)
		++Value;
}
FPacketFixed ScalarCopy(const FPacketFixed& Input)
{
	FPacketFixed Result;
	Result.Header = Input.Header;
	Result.Scalars = Input.Scalars;
	return Result;
}
void AddObservation(uint64& Value, uint64 Amount, bool& bSaturated)
{
	if (Amount > MAX_uint64 - Value)
	{
		Value = MAX_uint64;
		bSaturated = true;
	}
	else
		Value += Amount;
}
void AddWire(uint64& Value, int64 Amount, FVaRestInspectorRecordView& Row)
{
	if (Amount < 0)
		Row.bWireBytesUnknown = true;
	else
		AddObservation(Value, uint64(Amount), Row.bCountersSaturated);
}
template <typename T>
struct TStoreChunk
{
	FStoreCredit Credit;
	TStoreChunk* Prev = nullptr;
	int32 Count = 0;
	T* Values() { return reinterpret_cast<T*>(reinterpret_cast<uint8*>(this) + Align(sizeof(TStoreChunk), alignof(T))); }
	const T* Values() const { return reinterpret_cast<const T*>(reinterpret_cast<const uint8*>(this) + Align(sizeof(TStoreChunk), alignof(T))); }
};
struct FStoreBlockMeasure
{
	int64 Bytes = 0;
	int32 NumChunks = 0, PerChunk = 0;
	bool bSupported = false;
};
template <typename T>
FStoreBlockMeasure MeasureStoreBlock(const FAllocationAdapter& Adapter, int32 Count)
{
	FStoreBlockMeasure Result;
	if (Count < 0)
		return Result;
	if (Count == 0)
	{
		Result.bSupported = true;
		return Result;
	}
	constexpr uint32 ChunkAlignment = alignof(TStoreChunk<T>) > alignof(T) ? alignof(TStoreChunk<T>) : alignof(T);
	if (ChunkAlignment > 16)
		return Result;
	const SIZE_T Header = Align(sizeof(TStoreChunk<T>), alignof(T));
	if (Header >= SIZE_T(FNormalizedLimits::MaxMetadataBytes) || sizeof(T) > SIZE_T(FNormalizedLimits::MaxMetadataBytes) - Header)
		return Result;
	const int32 PerChunk = FMath::Min(int32((SIZE_T(FNormalizedLimits::MaxMetadataBytes) - Header) / sizeof(T)), Count);
	if (PerChunk <= 0)
		return Result;
	const int32 NumChunks = int32((int64(Count) + PerChunk - 1) / PerChunk);
	const auto DirectoryBound = Adapter.Bound(SIZE_T(NumChunks) * sizeof(TStoreChunk<T>*), alignof(TStoreChunk<T>*));
	if (!DirectoryBound.IsSet() || DirectoryBound.GetValue() > SIZE_T(MAX_int64) || !AddChecked(Result.Bytes, int64(DirectoryBound.GetValue()), MAX_int64))
		return FStoreBlockMeasure{};
	for (int32 Chunk = 0; Chunk < NumChunks; ++Chunk)
	{
		const int32 Elements = FMath::Min(PerChunk, Count - Chunk * PerChunk);
		const SIZE_T Request = Header + SIZE_T(Elements) * sizeof(T);
		const auto Bound = Adapter.Bound(Request, ChunkAlignment);
		if (!Bound.IsSet() || Bound.GetValue() > SIZE_T(MAX_int64) || !AddChecked(Result.Bytes, int64(Bound.GetValue()), MAX_int64))
			return FStoreBlockMeasure{};
	}
	Result.NumChunks = NumChunks;
	Result.PerChunk = PerChunk;
	Result.bSupported = true;
	return Result;
}
template <typename T>
FStoreBlockMeasure MeasureStoreBlock(const FBudgetAccount& A,int32 Count)
{ return A.Lifetime ? MeasureStoreBlock<T>(A.Lifetime->Allocator,Count) : FStoreBlockMeasure{}; }
template <typename T>
class TStoreBlock
{
public:
	~TStoreBlock() { Reset(); }
	bool IsAllocated() const { return Chunks != nullptr; }
	bool Allocate(TRefCountPtr<FBudgetAccount> Account, int32 InCount)
	{
		if (Chunks || !Account || !Account->Lifetime || InCount < 0)
			return false;
		if (InCount == 0)
			return true;
		const FStoreBlockMeasure Measure = MeasureStoreBlock<T>(*Account, InCount);
		if (!Measure.bSupported)
			return false;
		FAllocationAdapter& Adapter = Account->Lifetime->Allocator;
		const SIZE_T DirectoryRequest = SIZE_T(Measure.NumChunks) * sizeof(TStoreChunk<T>*);
		const auto DirectoryBound = Adapter.Bound(DirectoryRequest, alignof(TStoreChunk<T>*));
		if (!DirectoryBound.IsSet())
			return false;
		auto DirectoryReservation = FStoreCredit::Acquire(Account, int64(DirectoryBound.GetValue()));
		if (!DirectoryReservation.IsSet())
			return false;
		void* DirectoryMemory = Adapter.AllocateReserved(DirectoryRequest, alignof(TStoreChunk<T>*), DirectoryBound.GetValue());
		if (!DirectoryMemory)
			return false;
		DirectoryCredit = MoveTemp(DirectoryReservation.GetValue());
		bool bComplete = false;
		ON_SCOPE_EXIT
		{
			if (!bComplete)
				Reset();
		};
		Chunks = static_cast<TStoreChunk<T>**>(DirectoryMemory);
		Count = InCount;
		NumChunks = Measure.NumChunks;
		PerChunk = Measure.PerChunk;
		for (int32 Index = 0; Index < NumChunks; ++Index)
			Chunks[Index] = nullptr;
		for (int32 Index = 0; Index < NumChunks; ++Index)
		{
			const int32 Elements = FMath::Min(PerChunk, Count - Index * PerChunk);
			const SIZE_T Request = Align(sizeof(TStoreChunk<T>), alignof(T)) + SIZE_T(Elements) * sizeof(T);
			const auto Bound = Adapter.Bound(Request, alignof(TStoreChunk<T>) > alignof(T) ? alignof(TStoreChunk<T>) : alignof(T));
			if (!Bound.IsSet())
				return false;
			auto Reservation = FStoreCredit::Acquire(Account, int64(Bound.GetValue()));
			if (!Reservation.IsSet())
				return false;
			void* Memory = Adapter.AllocateReserved(Request, alignof(TStoreChunk<T>) > alignof(T) ? alignof(TStoreChunk<T>) : alignof(T), Bound.GetValue());
			if (!Memory)
				return false;
			auto* Chunk = new (Memory) TStoreChunk<T>();
			Chunk->Credit = MoveTemp(Reservation.GetValue());
			Chunk->Count = Elements;
			for (int32 Element = 0; Element < Elements; ++Element)
				new (Chunk->Values() + Element) T();
			Chunk->Prev = Last;
			Last = Chunk;
			Chunks[Index] = Chunk;
		}
		bComplete = true;
		return true;
	}
	void Reset()
	{
		if (!DirectoryCredit.GetAccount())
		{
			Chunks = nullptr;
			Last = nullptr;
			Count = NumChunks = PerChunk = 0;
			return;
		}
		FAllocationAdapter& Adapter = DirectoryCredit.GetAccount()->Lifetime->Allocator;
		while (Last)
		{
			TStoreChunk<T>* Next = Last->Prev;
			FStoreCredit Credit = MoveTemp(Last->Credit);
			for (int32 Index = 0; Index < Last->Count; ++Index)
				Last->Values()[Index].~T();
			Last->~TStoreChunk();
			Adapter.Free(Last);
			Last = Next;
			Credit.Reset();
		}
		if (Chunks)
			Adapter.Free(Chunks);
		Chunks = nullptr;
		Last = nullptr;
		Count = NumChunks = PerChunk = 0;
		DirectoryCredit.Reset();
	}
	T& operator[](int32 Index)
	{
		check(Index >= 0 && Index < Count);
		return Chunks[Index / PerChunk]->Values()[Index % PerChunk];
	}
	const T& operator[](int32 Index) const
	{
		check(Index >= 0 && Index < Count);
		return Chunks[Index / PerChunk]->Values()[Index % PerChunk];
	}

private:
	FStoreCredit DirectoryCredit;
	TStoreChunk<T>** Chunks = nullptr;
	TStoreChunk<T>* Last = nullptr;
	int32 Count = 0, NumChunks = 0, PerChunk = 0;
};
struct FClientEntry
{
	~FClientEntry() { Reset(); }
	void Reset()
	{
		if (Label)
			LabelCredit.GetAccount()->Lifetime->Allocator.Free(Label);
		Label = nullptr;
		Chars = 0;
		LabelCredit.Reset();
		ClientId = 0;
		ScopeId = 0;
		bCreated = false;
	}
	uint64 ClientId = 0, ScopeId = 0;
	FStoreCredit LabelCredit;
	TCHAR* Label = nullptr;
	int32 Chars = 0;
	bool bCreated = false;
};
// Fixed native scope metadata is included in the measured storage plan. No world/UObject survives capture.
struct FScopeEntry
{
 uint64 Id = 0, Session = 0;
 int32 PIEInstance = INDEX_NONE, Chars = 0;
 bool bOpen = false, bEditor = false, bCleared = false;
 TCHAR Label[129]{};
};
struct FNoteEntry
{
	FStorePacketPtr Owner;
	uint64 Serial = 0;
};
struct FTimelineSlot
{
	FVaRestInspectorTimelineEntry Value;
	uint64 NoteSerial = 0;
};
} // namespace

FStorePacketOwner::FStorePacketOwner(FStoreCredit&& InCredit, FPacket&& InData, FAllocationAdapter& InAllocator)
	: Credit(MoveTemp(InCredit))
	, Data(MoveTemp(InData))
	, Allocator(&InAllocator)
{
}
TOptional<int64> FStorePacketOwner::Charge(const FPacket& Packet, const FAllocationAdapter& Allocator)
{
	if (!Packet.IsValid())
		return {};
	const auto Wrapper = Allocator.Bound(sizeof(FStorePacketOwner), alignof(FStorePacketOwner));
	if (!Wrapper.IsSet() || Wrapper.GetValue() > SIZE_T(MAX_int64))
		return {};
	int64 Total = Packet.RetainedCapacity();
	if (!AddChecked(Total, int64(Wrapper.GetValue()), MAX_int64))
		return {};
	return Total;
}
bool FStorePacketOwner::CanTake(const FPacket& Packet, const FBudgetAccount* Budget, const FAllocationAdapter& Allocator)
{
	return Packet.IsValid() && Packet.Pending.IsValid() && Budget && Budget->Lifetime &&
		&Budget->Lifetime->Allocator == &Allocator && Packet.Allocator == &Allocator;
}
bool FStorePacketOwner::TryTake(FPacket& InOut, TRefCountPtr<FBudgetAccount> Budget, FAllocationAdapter& Allocator, FStorePacketPtr& Out)
{
	if (Out.IsValid() || !CanTake(InOut, Budget.GetReference(), Allocator))
		return false;
	const auto Needed = Charge(InOut, Allocator);
	if (!Needed.IsSet())
		return false;
	auto Reserved = FStoreCredit::Acquire(Budget, Needed.GetValue());
	if (!Reserved.IsSet())
		return false;
	const auto Wrapper = Allocator.Bound(sizeof(FStorePacketOwner), alignof(FStorePacketOwner));
	if (!Wrapper.IsSet())
		return false;
	void* Memory = Allocator.AllocateReserved(sizeof(FStorePacketOwner), alignof(FStorePacketOwner), Wrapper.GetValue());
	if (!Memory)
		return false;
	if (InOut.Pending.IsValid() && Budget->UsedBytes.load() >= Needed.GetValue())
		Allocator.Counters().OverlapObservations.fetch_add(1);
	auto* Owner = new (Memory) FStorePacketOwner(MoveTemp(Reserved.GetValue()), MoveTemp(InOut), Allocator);
	Owner->Data.Pending.Reset();
	Out.Reset(Owner);
	return true;
}
void FStorePacketDeleter::operator()(FStorePacketOwner* Object) const
{
	if (!Object)
		return;
	FStoreCredit Credit = MoveTemp(Object->Credit);
	FAllocationAdapter* Allocator = Object->Allocator;
	Object->~FStorePacketOwner();
	Allocator->Free(Object);
	Credit.Reset();
}
FVaRestInspectorPacketView FStorePacketOwner::View() const
{
	FVaRestInspectorPacketView Result;
	if (!Data.IsValid())
		return Result;
	check(Data.BackingRequest <= SIZE_T(MAX_int32));
	Result.Fixed = &Data.Fixed();
	Result.Backing = {static_cast<const uint8*>(Data.Backing), int32(Data.BackingRequest)};
	if (Data.ExcerptOwner)
		Result.Excerpt = {Data.ExcerptOwner->GetData(), FMath::Clamp(Data.Fixed().Scalars.ExcerptLimit, 0, Data.ExcerptOwner->Num())};
	return Result;
}

bool FDispatchHeaderOwner::TryTake(FPacket& InOut, TRefCountPtr<FBudgetAccount> Budget, FAllocationAdapter& Allocator,
	TSharedPtr<const FDispatchHeaderOwner, ESPMode::ThreadSafe>& Out)
{
	if (Out || !FStorePacketOwner::CanTake(InOut, Budget.GetReference(), Allocator) ||
		InOut.Fixed().Header.Kind != EVaRestTraceKind::AttemptDispatched || InOut.Fixed().Header.bMetadataOmitted || InOut.Headers().IsEmpty())
		return false;
	const auto Bound = Allocator.Bound(sizeof(FDispatchHeaderOwner), alignof(FDispatchHeaderOwner));
	if (!Bound.IsSet())
		return false;
	auto Candidate = MakeInspectorOwner<FDispatchHeaderOwner>(Budget, Allocator.GetSupport(), Bound.GetValue(), false);
	if (!Candidate || !FStorePacketOwner::TryTake(InOut, Budget, Allocator, Candidate->Packet))
		return false;
	Out = MoveTemp(Candidate);
	return true;
}
FVaRestInspectorPacketView FDispatchHeaderOwner::View() const
{
	return Packet ? Packet->View() : FVaRestInspectorPacketView();
}
bool FDispatchHeaderOwner::Matches(const FPacket& Other) const
{
	if (!Packet || !Other.IsValid() || Other.Fixed().Header.bMetadataOmitted)
		return false;
	const auto Existing = View();
	const auto Left = Existing.Pairs(Existing.Fixed->Headers);
	const auto Right = Other.Headers();
	if (Left.IsEmpty() || Left.Num() != Right.Num())
		return false;
	for (int32 Index = 0; Index < Left.Num(); ++Index)
		if (Existing.Read(Left[Index].First) != Other.Read(Right[Index].First) ||
			Existing.Read(Left[Index].Second) != Other.Read(Right[Index].Second))
			return false;
	return true;
}
void FDispatchSlotDeleter::operator()(FDispatchSlot* Slot) const
{
	if (!Slot)
		return;
	FStoreCredit Credit = MoveTemp(Slot->Credit);
	FAllocationAdapter& Allocator = Credit.GetAccount()->Lifetime->Allocator;
	Slot->~FDispatchSlot();
	Allocator.Free(Slot);
	Credit.Reset();
}

enum class EStoreIndexState : uint8
{
	Empty,
	Occupied,
	Deleted
};
struct FArrivalEntry
{
	int32 IndexSlot = INDEX_NONE;
	int32 Prev = INDEX_NONE, Next = INDEX_NONE;
	int32 NextFree = INDEX_NONE;
};
struct FClientLookupEntry
{
	EStoreIndexState State = EStoreIndexState::Empty;
	uint64 ClientId = 0;
	int32 ClientSlot = INDEX_NONE;
};
struct FStatsIndexEntry
{
	EStoreIndexState State = EStoreIndexState::Empty;
	FStatsGroupSlotPtr Group;
	FStatsGroupSlot* FixedGroup = nullptr;
	FStatsGroupSlot* Slot() const { return FixedGroup ? FixedGroup : Group.Get(); }
};
struct FLinkEntry
{
	uint64 FromRequestId = 0, ToRequestId = 0;
	FTicketedText QueueId;
	bool bAuth = false, bTargetEvicted = false, bOccupied = false;
	int32 ForwardIndexSlot = INDEX_NONE, TargetIndexSlot = INDEX_NONE;
	int32 PrevFifo = INDEX_NONE, NextFifo = INDEX_NONE;
	int32 PrevForTarget = INDEX_NONE, NextForTarget = INDEX_NONE;
	int32 NextFree = INDEX_NONE;
};
struct FLinkForwardEntry
{
	EStoreIndexState State = EStoreIndexState::Empty;
	int32 LinkSlot = INDEX_NONE;
};

// Socket frames use lazily admitted 64-slot chunks. Empty chunks return their charge immediately.
// The directory and every chunk are charged to the same store account as HTTP rows.
struct FSocketFrameSlot
{
 uint64 Id=0,AttemptId=0,Seq=0;
 double Time=0,Due=0;
 int64 Bytes=0;
 EVaRestTraceSocketDirection Direction=EVaRestTraceSocketDirection::In;
 EVaRestTraceSocketFrameKind Kind=EVaRestTraceSocketFrameKind::Text;
 EVaRestInspectorDetailState State=EVaRestInspectorDetailState::Absent;
 FStorePacketPtr Metadata,Excerpt;
};
struct FSocketFrameChunk
{
 FStoreCredit Credit;
 FSocketFrameSlot Slots[64];
};
class FSocketFrameStorage
{
public:
 ~FSocketFrameStorage() { Reset(); }
 int32 Num() const { return Count; }
 int32 Max() const { return Capacity; }
 FSocketFrameSlot& At(int32 Ordinal) const
 {
  check(Ordinal>=0 && Ordinal<Count); const int32 Index=(Head+Ordinal)%Capacity;
  check(Directory && Directory[Index/64]); return Directory[Index/64]->Slots[Index%64];
 }
 TOptional<int64> NewSlotCharge(const FBudgetAccount& Account,int32 DesiredCapacity) const
 {
  if (!Account.Lifetime || DesiredCapacity<=0 || DesiredCapacity>65536) return {};
  const int32 Cap=Capacity ? Capacity : DesiredCapacity;
  if (Count>=Cap) return {};
  const auto& Allocator=Account.Lifetime->Allocator; int64 Charge=0;
  if (!Directory)
  {
   const auto Bound=Allocator.Bound(SIZE_T((Cap+63)/64)*sizeof(FSocketFrameChunk*),alignof(FSocketFrameChunk*));
   if (!Bound.IsSet() || Bound.GetValue()>SIZE_T(MAX_int64)) return {}; Charge=int64(Bound.GetValue());
  }
  const int32 Next=(Head+Count)%Cap;
  if (!Directory || !Directory[Next/64])
  {
   const auto Bound=Allocator.Bound(sizeof(FSocketFrameChunk),alignof(FSocketFrameChunk));
   if (!Bound.IsSet() || Bound.GetValue()>SIZE_T(MAX_int64) || !AddChecked(Charge,int64(Bound.GetValue()),MAX_int64)) return {};
  }
  return Charge;
 }
 bool Contains(uint64 Id) const
 {
  // IDs normally increase. A worker can deliver an older frame after a newer one,
  // so only IDs above the high-water mark are guaranteed to be new.
  if (Id>HighestId) return false;
  for (int32 I=Count-1;I>=0;--I) if (At(I).Id==Id) return true;
  return false;
 }
 FSocketFrameSlot* Add(TRefCountPtr<FBudgetAccount> Account,int32 DesiredCapacity,uint64 Id)
 {
  if (!Account || !Account->Lifetime) return nullptr;
  auto& Allocator=Account->Lifetime->Allocator;
  if (!Directory)
  {
   const int32 Cap=FMath::Clamp(DesiredCapacity,1,65536); const int32 N=(Cap+63)/64; const SIZE_T Request=SIZE_T(N)*sizeof(FSocketFrameChunk*);
   const auto Bound=Allocator.Bound(Request,alignof(FSocketFrameChunk*)); if (!Bound.IsSet()) return nullptr;
   auto Credit=FStoreCredit::Acquire(Account,int64(Bound.GetValue())); if (!Credit.IsSet()) return nullptr;
   void* Memory=Allocator.AllocateReserved(Request,alignof(FSocketFrameChunk*),Bound.GetValue()); if (!Memory) return nullptr;
   Directory=static_cast<FSocketFrameChunk**>(Memory); FMemory::Memzero(Directory,Request); DirectoryCredit=MoveTemp(Credit.GetValue()); Capacity=Cap; Chunks=N;
  }
  if (Count>=Capacity) return nullptr;
  const int32 Next=(Head+Count)%Capacity;
  auto*& Chunk=Directory[Next/64];
  if (!Chunk)
  {
   const auto Bound=Allocator.Bound(sizeof(FSocketFrameChunk),alignof(FSocketFrameChunk)); if (!Bound.IsSet()) return nullptr;
   auto Credit=FStoreCredit::Acquire(Account,int64(Bound.GetValue())); if (!Credit.IsSet()) return nullptr;
   void* Memory=Allocator.AllocateReserved(sizeof(FSocketFrameChunk),alignof(FSocketFrameChunk),Bound.GetValue()); if (!Memory) return nullptr;
   Chunk=new(Memory) FSocketFrameChunk(); Chunk->Credit=MoveTemp(Credit.GetValue());
  }
  auto& Slot=Chunk->Slots[Next%64]; check(Slot.Id==0 && !Slot.Metadata && !Slot.Excerpt);
  Slot.Id=Id; HighestId=FMath::Max(HighestId,Id); ++Count; return &Slot;
 }
 void Pop()
 {
  check(Count>0 && Directory); const int32 Index=Head; auto*& Chunk=Directory[Index/64];
  Chunk->Slots[Index%64]=FSocketFrameSlot{}; Head=(Head+1)%Capacity; --Count;
  bool Empty=true; for (const auto& Slot:Chunk->Slots) if (Slot.Id) { Empty=false; break; }
  if (Empty)
  {
   auto Credit=MoveTemp(Chunk->Credit); auto& Allocator=Credit.GetAccount()->Lifetime->Allocator;
   Chunk->~FSocketFrameChunk(); Allocator.Free(Chunk); Chunk=nullptr; Credit.Reset();
  }
 }
 void Reset()
 {
  if (!Directory) return;
  auto& Allocator=DirectoryCredit.GetAccount()->Lifetime->Allocator;
  for (int32 I=0;I<Chunks;++I) if (auto* Chunk=Directory[I])
  {
   auto Credit=MoveTemp(Chunk->Credit); Chunk->~FSocketFrameChunk(); Allocator.Free(Chunk); Credit.Reset();
  }
  Allocator.Free(Directory); Directory=nullptr; Capacity=Chunks=Head=Count=0; HighestId=0; DirectoryCredit.Reset();
 }
private:
 FStoreCredit DirectoryCredit;
 uint64 HighestId=0;
 FSocketFrameChunk** Directory=nullptr;
 int32 Capacity=0,Chunks=0,Head=0,Count=0;
};
struct FSocketAttemptSlot
{
 uint64 Id=0;
 bool HasConnecting=false,HasOpened=false,HasClosed=false,Partial=false;
 FStorePacketPtr Connecting,Opened,Closed;
 // Optional strings may be lost; these closed-attempt scalars remain observable.
 int32 CloseCode=0,HttpStatus=0;
 double ConnectingAt=-1,OpenedAt=-1,ClosedAt=-1,ConnectMs=0,Delay=0;
 FName Failure;
 EVaRestTraceSocketCloseBy CloseBy=EVaRestTraceSocketCloseBy::Transport;
 EVaRestErrorKind ErrorKind=EVaRestErrorKind::None;
 bool Clean=false,Reconnect=false,GaveUp=false,ReadPaused=false;
};
struct FOwnedSocketAttempt
{
 FStoreCredit Credit;
 FSocketAttemptSlot Value;
};
struct FOwnedSocketAttemptDeleter
{
 void operator()(FOwnedSocketAttempt* Value) const
 {
  if (!Value) return; auto Credit=MoveTemp(Value->Credit); auto& Allocator=Credit.GetAccount()->Lifetime->Allocator;
  Value->~FOwnedSocketAttempt(); Allocator.Free(Value); Credit.Reset();
 }
};
using FSocketAttemptPtr=TUniquePtr<FOwnedSocketAttempt,FOwnedSocketAttemptDeleter>;
namespace
{
FVaRestInspectorSocketFrameView SocketFrameView(const FSocketFrameSlot&,uint64,FPacketFixed&);
FVaRestInspectorSocketAttemptView SocketAttemptView(const FSocketAttemptSlot&,uint64,FPacketFixed (&)[3]);
}

struct FSocketChannelCell
{
 uint64 Serial=0;
 FStorePacketPtr Archived;
};
struct FStore::FRow
{
	FVaRestInspectorRecordView Value;
	FRowKey Key;
	ELivenessEvidence Evidence = ELivenessEvidence::None;
	uint64 PresenceStamp = 0;
	FStorePacketPtr Started, Completed, RequestExcerpt, Marker;
	FTicketedText MarkerQueueId;
	// This permanently admitted fixed slot preserves all actual terminal
	// scalars even when optional Completed packet ownership is refused.
	FPacketFixed CompletionFixed;
	TStoreBlock<FNoteEntry> Notes;
	TStoreBlock<FTimelineSlot> Timeline;
	int32 NoteHead = 0, NumNotes = 0, TimelineHead = 0, NumTimeline = 0;
	uint64 NextNoteSerial = 0;
	FDispatchSlotPtr Dispatches[16];
	int32 NumDispatches = 0, PreviousDispatchSlot = INDEX_NONE;
	int32 IndexSlot = INDEX_NONE, DeadlineIndex = INDEX_NONE, ArrivalSlot = INDEX_NONE;
	FStatsCaptureState Stats;
	FSocketFrameStorage SocketFrames;
	TStoreBlock<FSocketChannelCell> SocketChannels;
	int32 NumSocketChannels = 0;
	FSocketAttemptPtr SocketAttempts[16];
	int32 NumSocketAttempts = 0, SocketPendingFrames = 0;
	double SocketClosedSeconds = 0;
	bool bSocketClosedSecondsKnown = false;
	bool bStatsStartObserved = false;
};
struct FStore::FLinkTargetEntry
{
	EStoreIndexState State = EStoreIndexState::Empty;
	uint64 ToRequestId = 0;
	int32 HeadSlot = INDEX_NONE, TailSlot = INDEX_NONE;
	int32 Count = 0, IndexSlot = INDEX_NONE;
};
// Native scalar census: at most 256 identities plus one unattributed overflow group.
// Recent identity windows are bounded, as are the store's physical-attempt ledgers.
struct FSocketStatsCell
{
 FVaRestInspectorSocketStats Value;
 uint64 Sequences[64]{};
 struct FFrame { uint64 SocketId=0,Id=0; } Frames[64];
 struct FAttempt { uint64 SocketId=0,Id=0; uint8 Phases=0; } Attempts[16];
 uint32 NextSeq=0,NextFrame=0,NextAttempt=0;
};
struct FStore::FStorage
{
	using EIndexState = EStoreIndexState;
	struct FIndexEntry
	{
		EIndexState State = EIndexState::Empty;
		FRowKey Key;
		TSharedPtr<FRow, ESPMode::ThreadSafe> Row;
		bool bRemovePending = false;
	};
	struct FDeadlineEntry
	{
		double Due = std::numeric_limits<double>::infinity();
		int32 IndexSlot = INDEX_NONE;
	};
	struct FRetainedIdEntry
	{
		uint64 RequestId = 0;
		int32 LookupSlot = INDEX_NONE;
		FStatsCaptureState Stats;
		ERowKeyKind Kind = ERowKeyKind::Http;
		uint64 ScopeId = 0;
		bool ContextKnown = false, Cleared = false;
	};
	struct FRetainedLookupEntry
	{
		EIndexState State = EIndexState::Empty;
		uint64 RequestId = 0;
		int32 RingSlot = INDEX_NONE;
		ERowKeyKind Kind = ERowKeyKind::Http;
	};
	explicit FStorage(FStoreCredit&& InCredit)
		: SelfCredit(MoveTemp(InCredit))
	{
	}
	FStoreCredit SelfCredit;
	TStoreBlock<FIndexEntry> Index;
	TStoreBlock<FArrivalEntry> Arrival;
	TStoreBlock<FClientEntry> Clients;
	TStoreBlock<FScopeEntry> Scopes;
	int32 NumScopes = 0;
	uint64 PIESession = 0;
	TStoreBlock<FClientLookupEntry> ClientLookup;
	TStoreBlock<FDeadlineEntry> DeadlineHeap;
	TStoreBlock<FRetainedIdEntry> RetainedIds;
	TStoreBlock<FRetainedLookupEntry> RetainedLookup;
	TStoreBlock<FStatsIndexEntry> StatsIndex;
	TStoreBlock<FSocketStatsCell> SocketStats;
	int32 NumSocketStats=0,SocketStatsCapacity=0;
	FStatsGroupSlotPtr OverflowStats;
	FStatsGroupSlot FirstNamed;
	bool bFirstNamedUsed = false;
	TStoreBlock<FLinkEntry> Links;
	TStoreBlock<FLinkForwardEntry> LinkForward;
	TStoreBlock<FLinkTargetEntry> LinkTargets;
	FStoreStoragePlan Plan;
	// Fixed, measured metadata. Process is canonical even before a Scope
	// observation; no weak UObject or arbitrary scope label is retained.
	bool bProcessObserved = false, bProcessOpen = false;
	struct FQueueLossTotals
	{
		uint64 Dropped = 0, Bytes = 0, Metadata = 0, Excerpts = 0;
	} ObservedLoss;
	bool bLossEpisode = false;
	int32 IndexCapacity = 0, MaxRows = 0, ClientCapacity = 0;
	int32 RetainedCapacity = 0, RetainedLookupCapacity = 0;
	int32 RetainedHead = 0, NumRetained = 0, NumDeadline = 0;
	int32 ArrivalHead = INDEX_NONE, ArrivalTail = INDEX_NONE, ArrivalFreeHead = INDEX_NONE, NextArrivalSlot = 0;
	int32 NumRows = 0, NumClients = 0;
	int32 NumStatsGroups = 0, NumLinkSlotsUsed = 0, NumLinks = 0;
	int32 LinkFreeHead = INDEX_NONE, LinkHead = INDEX_NONE, LinkTail = INDEX_NONE;
};
void FTicketedText::Reset()
{
	if (Data)
	{
		check(Credit.GetAccount() && Credit.GetAccount()->Lifetime);
		Credit.GetAccount()->Lifetime->Allocator.Free(const_cast<TCHAR*>(Data));
	}
	Data = nullptr;
	Chars = 0;
	Credit.Reset();
}
void FStatsGroupSlotDeleter::operator()(FStatsGroupSlot* Slot) const
{
	if (!Slot)
		return;
	FStoreCredit Credit = MoveTemp(Slot->ObjectCredit);
	FAllocationAdapter& Allocator = Credit.GetAccount()->Lifetime->Allocator;
	Slot->~FStatsGroupSlot();
	Allocator.Free(Slot);
	Credit.Reset();
}

namespace
{
uint32 HashRequestId(uint64 RequestId)
{
	return uint32(RequestId ^ (RequestId >> 32)) * 0x9e3779b9u;
}
uint32 HashRowKey(const FRowKey& Key)
{
	const uint32 IdHash = HashRequestId(Key.Id);
	return Key.Kind == ERowKeyKind::Http ? IdHash : HashCombine(IdHash, static_cast<uint32>(Key.Kind));
}
uint32 HashStatsKey(const FStatsKeyView& Key)
{
	uint32 Hash = GetTypeHash(Key.ScopeId);
	Hash = HashCombine(Hash, GetTypeHash(Key.ClientId));
	Hash = HashCombine(Hash, GetTypeHash(Key.Endpoint));
	return HashCombine(Hash, GetTypeHash(Key.Key));
}
uint32 HashLinkSeed(const FLinkSeed& Seed)
{
	uint32 Hash = GetTypeHash(Seed.FromRequestId);
	Hash = HashCombine(Hash, GetTypeHash(Seed.ToRequestId));
	Hash = HashCombine(Hash, GetTypeHash(Seed.QueueId));
	return HashCombine(Hash, Seed.bAuth ? 1u : 0u);
}
}

void FStore::ForEachRow(TFunctionRef<void(FRow&)> Visitor) const
{
	if (!Storage)
		return;
	for (int32 Slot = Storage->ArrivalHead; Slot != INDEX_NONE; Slot = Storage->Arrival[Slot].Next)
	{
		const int32 IndexSlot = Storage->Arrival[Slot].IndexSlot;
		check(IndexSlot >= 0 && IndexSlot < Storage->IndexCapacity && Storage->Index[IndexSlot].Row);
		Visitor(*Storage->Index[IndexSlot].Row);
	}
}
FStoreStoragePlan FStore::EffectiveStoragePlan() const
{
	return Storage ? Storage->Plan : FStoreStoragePlan{};
}
int32 FStore::NumClients() const
{
	return Storage ? Storage->NumClients : 0;
}
int32 FStore::NumStatsGroups() const
{
	return Storage ? Storage->NumStatsGroups : 0;
}
int32 FStore::NumLinks() const
{
	return Storage ? Storage->NumLinks : 0;
}
int64 FStore::RowStorageBound() const
{
	if (!Budget || !Budget->Lifetime)
		return 0;
	const auto Bound = Budget->Lifetime->Allocator.Bound(sizeof(FRow), alignof(FRow));
	return Bound.IsSet() ? int64(Bound.GetValue()) : 0;
}
int64 FStore::TimelineStorageBound() const
{
	if (!Budget || !Budget->Lifetime)
		return 0;
	const FStoreBlockMeasure Measure = MeasureStoreBlock<FTimelineSlot>(*Budget, FNormalizedLimits::TimelineSlots);
	return Measure.bSupported ? Measure.Bytes : 0;
}
bool FStore::CanReleaseWhole(const FRow& Row)
{
	return !Row.Value.bPinned &&
		(Row.Value.Kind == EVaRestInspectorRecordKind::Socket || Row.Value.Kind == EVaRestInspectorRecordKind::Marker || Row.Value.bTerminalKnown || Row.Value.bSealed ||
		 Row.Value.EndState == EVaRestInspectorEndState::CaptureInterrupted);
}
void FStore::FStorageDeleter::operator()(FStorage* Object) const
{
	if (!Object)
		return;
	FStoreCredit Credit = MoveTemp(Object->SelfCredit);
	FAllocationAdapter& Allocator = Credit.GetAccount()->Lifetime->Allocator;
	Object->~FStorage();
	Allocator.Free(Object);
	Credit.Reset();
}
FStore::FStore(const FNormalizedLimits& InLimits, TSharedRef<IVaRestClock, ESPMode::ThreadSafe> InClock)
	: Limits(InLimits)
	, RequestedLimits(InLimits)
	, Clock(TInPlaceType<TSharedRef<IVaRestClock,ESPMode::ThreadSafe>>(),MoveTemp(InClock))
{
	check(IsInGameThread());
	State.EffectiveStoreLimit = Limits.StoreBytes;
	State.RequestedStoreLimit = Limits.StoreBytes;
}
FStore::FStore(const FNormalizedLimits& L,FProductionClockTag,TSharedRef<FMonotonicReceiptClock,ESPMode::ThreadSafe> C)
 : Limits(L),RequestedLimits(L),Clock(TInPlaceType<TSharedRef<FMonotonicReceiptClock,ESPMode::ThreadSafe>>(),MoveTemp(C))
{
 check(IsInGameThread());
 State.EffectiveStoreLimit = Limits.StoreBytes;
 State.RequestedStoreLimit = Limits.StoreBytes;
}
double FStore::ReceiptNow() const
{
 return Clock.IsType<TSharedRef<IVaRestClock,ESPMode::ThreadSafe>>() ? Clock.Get<TSharedRef<IVaRestClock,ESPMode::ThreadSafe>>()->Now() : Clock.Get<TSharedRef<FMonotonicReceiptClock,ESPMode::ThreadSafe>>()->Now();
}
FStore::~FStore()
{
	check(IsInGameThread() && !bEnumerating);
	Storage.Reset();
}
bool FStore::CalibrateRows(FAllocationLifetime& Lifetime, std::atomic<int64>& StartupUsed, int64 StartupLimit)
{
	check(IsInGameThread());
	using D = TInspectorDeleter<FRow>;
	using C = SharedPointerInternals::TReferenceControllerWithDeleter<FRow, D, ESPMode::ThreadSafe>;
	using HeaderD = TInspectorDeleter<FDispatchHeaderOwner>;
	using HeaderC = SharedPointerInternals::TReferenceControllerWithDeleter<FDispatchHeaderOwner, HeaderD, ESPMode::ThreadSafe>;
	using SnapshotD = TInspectorDeleter<FVaRestInspectorSnapshot>;
	using SnapshotC = SharedPointerInternals::TReferenceControllerWithDeleter<FVaRestInspectorSnapshot, SnapshotD, ESPMode::ThreadSafe>;
	constexpr uint32 RowNewAlignment = sizeof(C) <= 8 ? 8 : __STDCPP_DEFAULT_NEW_ALIGNMENT__;
	constexpr uint32 HeaderNewAlignment = sizeof(HeaderC) <= 8 ? 8 : __STDCPP_DEFAULT_NEW_ALIGNMENT__;
	constexpr uint32 SnapshotNewAlignment = sizeof(SnapshotC) <= 8 ? 8 : __STDCPP_DEFAULT_NEW_ALIGNMENT__;
	static_assert(sizeof(C) == sizeof(HeaderC) && sizeof(C) == sizeof(SnapshotC) && sizeof(C) > 0 && sizeof(C) <= 1024,
		"Shared retained calibration requires equal concrete controller requests");
	static_assert(alignof(C) > 0 && alignof(C) <= 16 && alignof(HeaderC) > 0 && alignof(HeaderC) <= 16 &&
		alignof(SnapshotC) > 0 && alignof(SnapshotC) <= 16 && RowNewAlignment == HeaderNewAlignment && RowNewAlignment == SnapshotNewAlignment,
		"All concrete controllers must use the calibrated ordinary new alignment");
	return Lifetime.Allocator.Calibrate(StartupUsed, StartupLimit, sizeof(C), alignof(C)) &&
		HasInspectorControllerCalibration<FRow>(Lifetime) && HasInspectorControllerCalibration<FDispatchHeaderOwner>(Lifetime) &&
		HasInspectorControllerCalibration<FVaRestInspectorSnapshot>(Lifetime);
}
FStoreStoragePlan FStore::MeasureStoragePlan(const FNormalizedLimits& L,const FBudgetAccount& A)
{ if (!A.Lifetime) return {}; FNormalizedLimits Measured=L; Measured.StoreBytes=A.Limit; return MeasureProductionStoragePlan(Measured,A.Lifetime->Allocator,A.BootstrapBytes); }
FStoreStoragePlan FStore::MeasureProductionStoragePlan(const FNormalizedLimits& InLimits,const FAllocationAdapter& Allocator,int64 Bootstrap)
{
	FStoreStoragePlan Plan;
	const auto SelfBound = Allocator.Bound(sizeof(FStorage), alignof(FStorage));
	const auto RowBound = Allocator.Bound(sizeof(FRow), alignof(FRow));
	const auto PacketBound = Allocator.Bound(sizeof(FPacketFixed), alignof(FPacketFixed));
	const auto OwnerBound = Allocator.Bound(sizeof(FStorePacketOwner), alignof(FStorePacketOwner));
	const auto OverflowBound = Allocator.Bound(sizeof(FStatsGroupSlot), alignof(FStatsGroupSlot));
	if (!SelfBound.IsSet() || !RowBound.IsSet() || !PacketBound.IsSet() || !OwnerBound.IsSet() || !OverflowBound.IsSet())
		return Plan;
	const auto NextPow2 = [](int32 Needed) {
		int32 Capacity = 2;
		while (Capacity < Needed)
			Capacity *= 2;
		return Capacity;
	};
	Plan.MaxRows = InLimits.MaxRecords;
	Plan.ClientCapacity = FNormalizedLimits::Clients;
	Plan.ScopeCapacity = 256;
	Plan.StatsGroupCapacity = FNormalizedLimits::StatsGroups;
	Plan.LinkCapacity = FNormalizedLimits::Links;
	while (true)
	{
		Plan.IndexCapacity = NextPow2(Plan.MaxRows * 2);
		Plan.ArrivalCapacity = Plan.MaxRows;
		Plan.ClientLookupCapacity = NextPow2(Plan.ClientCapacity * 2);
		Plan.DeadlineCapacity = Plan.MaxRows;
		Plan.RetainedCapacity = FMath::Min(FNormalizedLimits::Tombstones, Plan.MaxRows);
		Plan.RetainedLookupCapacity = NextPow2(Plan.RetainedCapacity * 2);
		const int32 NamedStats = FMath::Max(0, Plan.StatsGroupCapacity - 1);
		Plan.StatsIndexCapacity = NamedStats ? NextPow2(NamedStats * 2) : 0;
		Plan.LinkIndexCapacity = NextPow2(Plan.LinkCapacity * 2);
		Plan.LinkTargetCapacity = NextPow2(Plan.LinkCapacity * 2);
		Plan.FixedBytes = Bootstrap;
		Plan.MinimumHttpBytes = 0;
		bool bValid = AddChecked(Plan.FixedBytes, int64(SelfBound.GetValue()), MAX_int64) &&
			AddChecked(Plan.FixedBytes, int64(OverflowBound.GetValue()), MAX_int64) &&
			AddChecked(Plan.MinimumHttpBytes, int64(RowBound.GetValue()), MAX_int64) &&
			AddChecked(Plan.MinimumHttpBytes, 4096, MAX_int64) &&
			AddChecked(Plan.MinimumHttpBytes, int64(PacketBound.GetValue()), MAX_int64) &&
			AddChecked(Plan.MinimumHttpBytes, int64(OwnerBound.GetValue()), MAX_int64);
		const auto AddMeasure = [&Plan](const FStoreBlockMeasure& Measure) {
			return Measure.bSupported && AddChecked(Plan.FixedBytes, Measure.Bytes, MAX_int64);
		};
		bValid = bValid && AddMeasure(MeasureStoreBlock<FStorage::FIndexEntry>(Allocator, Plan.IndexCapacity)) &&
			AddMeasure(MeasureStoreBlock<FArrivalEntry>(Allocator, Plan.ArrivalCapacity)) &&
			AddMeasure(MeasureStoreBlock<FClientEntry>(Allocator, Plan.ClientCapacity)) &&
			AddMeasure(MeasureStoreBlock<FScopeEntry>(Allocator, Plan.ScopeCapacity)) &&
			AddMeasure(MeasureStoreBlock<FClientLookupEntry>(Allocator, Plan.ClientLookupCapacity)) &&
			AddMeasure(MeasureStoreBlock<FStorage::FDeadlineEntry>(Allocator, Plan.DeadlineCapacity)) &&
			AddMeasure(MeasureStoreBlock<FStorage::FRetainedIdEntry>(Allocator, Plan.RetainedCapacity)) &&
			AddMeasure(MeasureStoreBlock<FStorage::FRetainedLookupEntry>(Allocator, Plan.RetainedLookupCapacity)) &&
			AddMeasure(MeasureStoreBlock<FStatsIndexEntry>(Allocator, Plan.StatsIndexCapacity)) &&
			AddMeasure(MeasureStoreBlock<FLinkEntry>(Allocator, Plan.LinkCapacity)) &&
			AddMeasure(MeasureStoreBlock<FLinkForwardEntry>(Allocator, Plan.LinkIndexCapacity)) &&
			AddMeasure(MeasureStoreBlock<FLinkTargetEntry>(Allocator, Plan.LinkTargetCapacity));
		if (!bValid)
		{
			Plan.bSupported = false;
			Plan.bFits = false;
			return Plan;
		}
		Plan.bSupported = true;
		Plan.bFits = Plan.FixedBytes <= InLimits.StoreBytes / 4 && Plan.FixedBytes + Plan.MinimumHttpBytes <= InLimits.StoreBytes;
		if (Plan.bFits)
			return Plan;
		if (Plan.ScopeCapacity > 1)
			Plan.ScopeCapacity /= 2;
		else if (Plan.ClientCapacity > 1)
			Plan.ClientCapacity /= 2;
		else if (Plan.StatsGroupCapacity > 1)
			Plan.StatsGroupCapacity /= 2;
		else if (Plan.LinkCapacity > 1)
			Plan.LinkCapacity /= 2;
		else if (Plan.MaxRows > 1)
			Plan.MaxRows /= 2;
		else
			return Plan;
	}
}
bool FStore::Initialize(TRefCountPtr<FBudgetAccount> InAccount)
{
	check(IsInGameThread());
	if (!InAccount || InAccount->Identity == 0 ||
		(OriginatingAccountIdentity != 0 && OriginatingAccountIdentity != InAccount->Identity))
		return false;
	const uint64 Identity = InAccount->Identity;
	if (!InitializeStorage(MoveTemp(InAccount)))
		return false;
	OriginatingAccountIdentity = Identity;
	return true;
}
bool FStore::InitializeStorage(TRefCountPtr<FBudgetAccount> A)
{
 check(IsInGameThread());
 if (bEnumerating) return false;
 if (Storage) return Budget==A;
 FStoragePtr Candidate;
 EStorageFailure Failure=EStorageFailure::None;
 if (!BuildStorage(Limits,A,Candidate,Failure)) { if (Failure==EStorageFailure::Unsupported) Increment(State.UnsupportedAllocator); else Increment(State.RefusedRows); return false; }
 ProductionDomain=A->Domain; Budget=MoveTemp(A); Storage=MoveTemp(Candidate); return true;
}
bool FStore::BuildStorage(const FNormalizedLimits& ExplicitLimits,TRefCountPtr<FBudgetAccount> InAccount,FStoragePtr& Out,EStorageFailure& Failure)
{
 Failure=EStorageFailure::Unsupported;
	check(IsInGameThread());
	if (!InAccount || !InAccount->Lifetime || InAccount->Limit != ExplicitLimits.StoreBytes ||
		InAccount->BootstrapBytes < 4096 || InAccount->BootstrapBytes > InAccount->Limit ||
		ExplicitLimits.MaxRecords < 1 || ExplicitLimits.MaxRecords > 65536 || ExplicitLimits.StoreBytes <= 0 ||
		!HasInspectorControllerCalibration<FRow>(*InAccount->Lifetime) ||
		!HasInspectorControllerCalibration<FDispatchHeaderOwner>(*InAccount->Lifetime) ||
		!HasInspectorControllerCalibration<FVaRestInspectorSnapshot>(*InAccount->Lifetime))
	{

		return false;
	}
	const FStoreStoragePlan Plan = MeasureStoragePlan(ExplicitLimits, *InAccount);
	if (!Plan.bSupported)
	{

		return false;
	}
	if (!Plan.bFits)
	{
		Failure=EStorageFailure::Refused;
		return false;
	}
	FAllocationAdapter& Allocator = InAccount->Lifetime->Allocator;
	const auto SelfBound = Allocator.Bound(sizeof(FStorage), alignof(FStorage));
	if (!SelfBound.IsSet())
	{

		return false;
	}
	auto Credit = FStoreCredit::Acquire(InAccount, int64(SelfBound.GetValue()));
	if (!Credit.IsSet())
	{
		Failure=EStorageFailure::Refused;
		return false;
	}
	void* Memory = Allocator.AllocateReserved(sizeof(FStorage), alignof(FStorage), SelfBound.GetValue());
	if (!Memory)
	{

		return false;
	}
	TUniquePtr<FStorage, FStorageDeleter> Candidate(new (Memory) FStorage(MoveTemp(Credit.GetValue())));
	if (!Candidate->Index.Allocate(InAccount, Plan.IndexCapacity) || !Candidate->Arrival.Allocate(InAccount, Plan.ArrivalCapacity) ||
		!Candidate->Scopes.Allocate(InAccount, Plan.ScopeCapacity) || !Candidate->Clients.Allocate(InAccount, Plan.ClientCapacity) || !Candidate->ClientLookup.Allocate(InAccount, Plan.ClientLookupCapacity) ||
		!Candidate->DeadlineHeap.Allocate(InAccount, Plan.DeadlineCapacity) || !Candidate->RetainedIds.Allocate(InAccount, Plan.RetainedCapacity) ||
		!Candidate->RetainedLookup.Allocate(InAccount, Plan.RetainedLookupCapacity) || !Candidate->StatsIndex.Allocate(InAccount, Plan.StatsIndexCapacity) ||
		!Candidate->Links.Allocate(InAccount, Plan.LinkCapacity) || !Candidate->LinkForward.Allocate(InAccount, Plan.LinkIndexCapacity) ||
		!Candidate->LinkTargets.Allocate(InAccount, Plan.LinkTargetCapacity))
	{
		Failure=EStorageFailure::Refused;
		return false;
	}
	const auto OverflowBound = Allocator.Bound(sizeof(FStatsGroupSlot), alignof(FStatsGroupSlot));
	if (!OverflowBound.IsSet())
	{

		return false;
	}
	auto OverflowCredit = FStoreCredit::Acquire(InAccount, int64(OverflowBound.GetValue()));
	if (!OverflowCredit.IsSet())
	{
		Failure=EStorageFailure::Refused;
		return false;
	}
	void* OverflowMemory = Allocator.AllocateReserved(sizeof(FStatsGroupSlot), alignof(FStatsGroupSlot), OverflowBound.GetValue());
	if (!OverflowMemory)
	{

		return false;
	}
	Candidate->OverflowStats.Reset(new (OverflowMemory) FStatsGroupSlot());
	Candidate->OverflowStats->ObjectCredit = MoveTemp(OverflowCredit.GetValue());
	Candidate->OverflowStats->Value.bOverflow = true;
	Candidate->NumStatsGroups = 1;
	Candidate->IndexCapacity = Plan.IndexCapacity;
	Candidate->MaxRows = Plan.MaxRows;
	Candidate->ClientCapacity = Plan.ClientCapacity;
	Candidate->RetainedCapacity = Plan.RetainedCapacity;
	Candidate->RetainedLookupCapacity = Plan.RetainedLookupCapacity;
	Candidate->Plan = Plan;
	Out=MoveTemp(Candidate); Failure=EStorageFailure::None;
	return true;
}
FStore::FRow* FStore::Find(uint64 RequestId) const
{
	return FindRow(FRowKey(RequestId));
}
FStore::FRow* FStore::FindRow(const FRowKey& Key) const
{
	if (!Storage || Key.Id == 0)
		return nullptr;
	const uint32 Mask = uint32(Storage->IndexCapacity - 1);
	const uint32 Start = HashRowKey(Key);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const auto& Entry = Storage->Index[int32((Start + Offset) & Mask)];
		if (Entry.State == FStorage::EIndexState::Empty)
			return nullptr;
		if (Entry.State == FStorage::EIndexState::Occupied && Entry.Key.Kind == Key.Kind && Entry.Key.Id == Key.Id)
			return Entry.Row.Get();
	}
	return nullptr;
}
void FStore::AppendArrival(FRow& Row)
{
	check(Storage && Row.IndexSlot >= 0 && Row.IndexSlot < Storage->IndexCapacity && Row.ArrivalSlot == INDEX_NONE);
	int32 Slot = Storage->ArrivalFreeHead;
	if (Slot != INDEX_NONE)
		Storage->ArrivalFreeHead = Storage->Arrival[Slot].NextFree;
	else
		Slot = Storage->NextArrivalSlot++;
	check(Slot >= 0 && Slot < Storage->Plan.ArrivalCapacity && Storage->NextArrivalSlot <= Storage->Plan.ArrivalCapacity);
	auto& Entry = Storage->Arrival[Slot];
	Entry.IndexSlot = Row.IndexSlot;
	Entry.Prev = Storage->ArrivalTail;
	Entry.Next = INDEX_NONE;
	Entry.NextFree = INDEX_NONE;
	if (Storage->ArrivalTail != INDEX_NONE)
		Storage->Arrival[Storage->ArrivalTail].Next = Slot;
	else
		Storage->ArrivalHead = Slot;
	Storage->ArrivalTail = Slot;
	Row.ArrivalSlot = Slot;
	++Storage->NumRows;
}
void FStore::UnlinkArrival(FRow& Row)
{
	check(Storage && Row.ArrivalSlot >= 0 && Row.ArrivalSlot < Storage->Plan.ArrivalCapacity);
	const int32 Slot = Row.ArrivalSlot;
	auto& Entry = Storage->Arrival[Slot];
	check(Entry.IndexSlot == Row.IndexSlot && Storage->NumRows > 0);
	if (Entry.Prev != INDEX_NONE)
		Storage->Arrival[Entry.Prev].Next = Entry.Next;
	else
		Storage->ArrivalHead = Entry.Next;
	if (Entry.Next != INDEX_NONE)
		Storage->Arrival[Entry.Next].Prev = Entry.Prev;
	else
		Storage->ArrivalTail = Entry.Prev;
	const int32 PreviousFree = Storage->ArrivalFreeHead;
	Entry = FArrivalEntry{};
	Entry.NextFree = PreviousFree;
	Storage->ArrivalFreeHead = Slot;
	Row.ArrivalSlot = INDEX_NONE;
	--Storage->NumRows;
}
void FStore::ResetArrival()
{
	if (!Storage)
		return;
	for (int32 Index = 0; Index < Storage->Plan.ArrivalCapacity; ++Index)
		Storage->Arrival[Index] = FArrivalEntry{};
	Storage->ArrivalHead = Storage->ArrivalTail = Storage->ArrivalFreeHead = INDEX_NONE;
	Storage->NextArrivalSlot = 0;
	Storage->NumRows = 0;
}
bool FStore::MakeAdmissionRoom(const FAdmissionRequest& Request)
{
	if (!Storage || !Budget || bEnumerating || Request.NewRows < 0 || Request.NewBytes < 0)
		return false;
	RefreshLossWitness();
	const auto Available = [&] {
		return Request.NewRows <= Storage->MaxRows - Storage->NumRows &&
			Request.NewBytes <= Budget->Limit - Budget->UsedBytes.load(std::memory_order_acquire);
	};
	int32 Scanned = 0;
	int32 Arrival = Storage->ArrivalHead;
	while (!Available() && Arrival != INDEX_NONE && Scanned < Limits.MaxRecords)
	{
		const int32 Current = Arrival;
		Arrival = Storage->Arrival[Current].Next;
		const int32 IndexSlot = Storage->Arrival[Current].IndexSlot;
		if (IndexSlot == Request.Anchors.MutationIndexSlot || IndexSlot == Request.Anchors.BorrowedSourceIndexSlot)
		{
			++Scanned;
			continue;
		}
		FRow& Row = *Storage->Index[IndexSlot].Row;
		if (Row.Value.Kind == EVaRestInspectorRecordKind::Socket)
			while (!Available() && Row.SocketFrames.Num()) DropSocketFrame(Row);
		if (!Available() && CanReleaseWhole(Row))
			RemoveEligibleRowNow(IndexSlot);
		++Scanned;
	}
	if (Request.NewRows > Storage->MaxRows - Storage->NumRows)
		return false;
	if (Request.NewBytes > 0)
	{
		Arrival = Storage->ArrivalHead;
		Scanned = 0;
		while (!Available() && Arrival != INDEX_NONE && Scanned < Limits.MaxRecords)
		{
			const int32 Current = Arrival;
			Arrival = Storage->Arrival[Current].Next;
			const int32 IndexSlot = Storage->Arrival[Current].IndexSlot;
			if (IndexSlot == Request.Anchors.MutationIndexSlot || IndexSlot == Request.Anchors.BorrowedSourceIndexSlot)
			{
				++Scanned;
				continue;
			}
			FRow& Row = *Storage->Index[IndexSlot].Row;
			if (Row.Value.Kind == EVaRestInspectorRecordKind::Socket)
				while (!Available() && Row.SocketFrames.Num()) DropSocketFrame(Row);
			if (Row.Value.bPinned && !Row.Value.bSealed && Row.Value.DispatchHistory == EVaRestInspectorDispatchHistory::KnownNeverDispatched)
				TrimPinnedDetails(Row);
			++Scanned;
		}
	}
	return Available();
}
bool FStore::TakePacket(FRow& Anchor, FPacket& Packet, FStorePacketPtr& Out)
{
	if (Out.IsValid())
		return false;
	const auto Needed = FStorePacketOwner::Charge(Packet, Budget->Lifetime->Allocator);
	if (!Needed.IsSet())
		return false;
	FAdmissionAnchors Anchors{Anchor.IndexSlot, INDEX_NONE};
	if (!MakeAdmissionRoom({0, Needed.GetValue(), Anchors}))
		return false;
	return FStorePacketOwner::TryTake(Packet, Budget, Budget->Lifetime->Allocator, Out);
}
bool FStore::TakeHeader(FRow& Anchor, FPacket& Packet, TSharedPtr<const FDispatchHeaderOwner, ESPMode::ThreadSafe>& Out)
{
	if (Out)
		return false;
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const auto PacketCharge = FStorePacketOwner::Charge(Packet, Allocator);
	const auto OwnerBound = Allocator.Bound(sizeof(FDispatchHeaderOwner), alignof(FDispatchHeaderOwner));
	if (!PacketCharge.IsSet() || !OwnerBound.IsSet())
		return false;
	int64 Needed = 4096;
	if (!AddChecked(Needed, int64(OwnerBound.GetValue()), MAX_int64) || !AddChecked(Needed, PacketCharge.GetValue(), MAX_int64))
		return false;
	if (!MakeAdmissionRoom({0, Needed, {Anchor.IndexSlot, INDEX_NONE}}))
		return false;
	return FDispatchHeaderOwner::TryTake(Packet, Budget, Allocator, Out);
}
FStore::FRow* FStore::AdmitRow(const FRowKey& Key, bool bPartial, const FAdmissionAnchors& Anchors)
{
	if (!Storage || Key.Id == 0 || (Key.Kind == ERowKeyKind::Http && Key.Id == 0) || NextArrival == MAX_uint64)
	{
		Increment(State.RefusedRows);
		return nullptr;
	}
	const uint32 Mask = uint32(Storage->IndexCapacity - 1);
	const uint32 Start = HashRowKey(Key);
	int32 Slot = INDEX_NONE;
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Candidate = int32((Start + Offset) & Mask);
		auto& Entry = Storage->Index[Candidate];
		if (Entry.State == FStorage::EIndexState::Occupied)
		{
			if (Entry.Key.Kind == Key.Kind && Entry.Key.Id == Key.Id)
				return Entry.Row.Get();
			continue;
		}
		if (Entry.State == FStorage::EIndexState::Deleted)
		{
			if (Slot == INDEX_NONE)
				Slot = Candidate;
			continue;
		}
		if (Slot == INDEX_NONE)
			Slot = Candidate;
		break;
	}
	if (Slot == INDEX_NONE)
	{
		Increment(State.RefusedRows);
		return nullptr;
	}
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const auto Bound = Allocator.Bound(sizeof(FRow), alignof(FRow));
	if (!Bound.IsSet())
	{
		Increment(State.UnsupportedAllocator);
		Increment(State.RefusedRows);
		return nullptr;
	}
	int64 Needed = int64(Bound.GetValue());
	if (!AddChecked(Needed, 4096, MAX_int64))
	{
		Increment(State.RefusedRows);
		return nullptr;
	}
	if (!MakeAdmissionRoom({1, Needed, Anchors}))
	{
		Increment(State.RefusedRows);
		return nullptr;
	}
	auto Row = MakeInspectorOwner<FRow>(Budget, Allocator.GetSupport(), Bound.GetValue(), false);
	if (!Row)
	{
		Increment(State.RefusedRows);
		return nullptr;
	}
	Row->Key = Key;
	Row->Value.Kind = Key.Kind == ERowKeyKind::Http ? EVaRestInspectorRecordKind::Http : Key.Kind == ERowKeyKind::Socket ? EVaRestInspectorRecordKind::Socket : EVaRestInspectorRecordKind::Marker;
	Row->Value.RequestId = Key.Kind == ERowKeyKind::Http || Key.Kind == ERowKeyKind::Socket ? Key.Id : 0;
	Row->Value.bPartial = bPartial;
	Row->Value.ArrivalOrdinal = ++NextArrival;
	Row->Value.BirthMetadataOrdinal = LastConsumedMetadataOrdinal;
	Row->Value.DispatchHistory = EVaRestInspectorDispatchHistory::Unknown;
	Row->Value.StartedHeadersState = EVaRestInspectorHeadersState::Unknown;
	if (Key.Kind == ERowKeyKind::Http)
		if (const FStatsCaptureState* Retained = RetainedStats(Key.Id))
			Row->Stats = *Retained;
	Row->IndexSlot = Slot;
	Storage->Index[Slot].State = FStorage::EIndexState::Occupied;
	Storage->Index[Slot].Key = Key;
	Storage->Index[Slot].Row = MoveTemp(Row);
	Storage->Index[Slot].bRemovePending = false;
	AppendArrival(*Storage->Index[Slot].Row);
	FRow* Result = Storage->Index[Slot].Row.Get();
	Touch(*Result);
	return Result;
}
void FStore::Touch(FRow& Row) const
{
	if (Row.Value.Kind != EVaRestInspectorRecordKind::Socket) DeriveCompletionPhases(Row.Value);
	Increment(RevisionValue);
	Row.Value.Revision = RevisionValue;
}
void FStore::SetStartedScalars(FRow& Row, const FPacketScalars& Scalars)
{
	Row.Value.ScopeId = Scalars.ScopeId;
	Row.Value.ClientId = Scalars.ClientId;
	Row.Value.bContextKnown = true;
	if (!Row.Started && Row.Value.ObservedDispatches == 0 && Row.Evidence != ELivenessEvidence::Snapshot)
		Row.Value.CurrentAttempt = FMath::Max(Row.Value.CurrentAttempt, Scalars.CurrentAttempt);
	if (!Row.Value.bStartedAtKnown && FMath::IsFinite(Scalars.StartedAt) && Scalars.StartedAt >= 0)
	{
		Row.Value.StartedAt = Scalars.StartedAt;
		Row.Value.bStartedAtKnown = true;
	}
	if (!Row.Value.bStartUtcKnown && Scalars.StartUtc.GetTicks() != 0)
	{
		Row.Value.StartUtc = Scalars.StartUtc;
		Row.Value.bStartUtcKnown = true;
	}
	Row.Value.bPartial |= EnumHasAnyFlags(Scalars.Flags, EVaRestTraceRequestFlags::Partial);
	if (Scalars.bExcerptPending && Row.Value.RequestExcerptState == EVaRestInspectorDetailState::Absent)
		Row.Value.RequestExcerptState = EVaRestInspectorDetailState::Pending;
}
FStatsGroup* FStore::ResolveStats(FStatsGroupToken Token)
{
	return const_cast<FStatsGroup*>(static_cast<const FStore*>(this)->ResolveStats(Token));
}
const FStatsGroup* FStore::ResolveStats(FStatsGroupToken Token) const
{
	if (!Storage)
		return nullptr;
	if (Token.IndexSlot == INDEX_NONE)
		return Storage->OverflowStats ? &Storage->OverflowStats->Value : nullptr;
	if (Token.IndexSlot < 0 || Token.IndexSlot >= Storage->Plan.StatsIndexCapacity)
		return nullptr;
	const auto& Entry = Storage->StatsIndex[Token.IndexSlot];
	return Entry.State == EStoreIndexState::Occupied && Entry.Slot() ? &Entry.Slot()->Value : nullptr;
}
void FStore::BindStatsKey(FRow& Row, const FStatsKeyView* Key)
{
	if (Row.Stats.bKeyBound)
		return;
	Row.Stats.bKeyBound = true;
	Row.Stats.Group = {};
	if (!Key)
	{
		Increment(State.OmittedStatsGroups);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return;
	}
	FStatsGroup* Selected = FindOrAdmitStatsGroup(*Key, {Row.IndexSlot, INDEX_NONE});
	if (!Selected || Selected->bOverflow)
		return;
	for (int32 Index = 0; Index < Storage->Plan.StatsIndexCapacity; ++Index)
		if (Storage->StatsIndex[Index].State == EStoreIndexState::Occupied && Storage->StatsIndex[Index].Slot() &&
			&Storage->StatsIndex[Index].Slot()->Value == Selected)
		{
			Row.Stats.Group.IndexSlot = Index;
			return;
		}
	checkNoEntry();
}
void FStore::ObserveStatsFlags(FRow& Row)
{
	if (Row.Key.Kind != ERowKeyKind::Http)
		return;
	FStatsGroup* Group = ResolveStats(Row.Stats.Group);
	if (!Group)
		return;
	if (Row.Value.bPartial)
		Group->bWireBytesUnknown = true;
	if (Row.Value.bPartial && !Row.Stats.bPartialSeen)
	{
		Row.Stats.bPartialSeen = true;
		AddObservation(Group->Partial, 1, Group->bSaturated);
	}
	if (!Row.Value.bActualCompletionObserved && Row.Value.EndState == EVaRestInspectorEndState::CaptureInterrupted && !Row.Stats.bIncompleteSeen)
	{
		Row.Stats.bIncompleteSeen = true;
		AddObservation(Group->Incomplete, 1, Group->bSaturated);
	}
}
void FStore::ObserveStatsStarted(FRow& Row, const FPacketFixed& Fixed, const FStatsKeyView* Key, bool bSnapshot, bool bReplay)
{
	BindStatsKey(Row, Key);
	if (Row.Value.bStartedAtKnown && FMath::IsFinite(Row.Value.StartedAt) && Row.Value.StartedAt >= 0)
		Row.Stats.StartTime = EStatsStartTime::Known;
	else if (!FMath::IsFinite(Fixed.Scalars.StartedAt))
		Row.Stats.StartTime = EStatsStartTime::NonFinite;
	else if (!Row.bStatsStartObserved)
		Row.Stats.StartTime = EStatsStartTime::Unknown;
	Row.bStatsStartObserved = true;
	FStatsGroup* Group = ResolveStats(Row.Stats.Group);
	if (Group && !bSnapshot && !Row.Stats.bStartedSeen)
	{
		Row.Stats.bStartedSeen = true;
		AccumulateStatsStarted(*Group);
		if (bReplay && !Row.Stats.bReplayedSeen)
		{
			Row.Stats.bReplayedSeen = true;
			AddObservation(Group->Replayed, 1, Group->bSaturated);
		}
	}
	ObserveStatsFlags(Row);
}
FStatsPhysicalDecision FStore::ObserveStatsPhysical(FRow& Row, const FPacketHeader& Header, const FPacketScalars& Scalars)
{
	check(Scalars.DispatchId != 0 && !Row.Value.bTerminalKnown && !Row.Value.bSealed);
	const bool bDispatched = Header.Kind == EVaRestTraceKind::AttemptDispatched;
	FStatsPhysicalCell* Cell = nullptr;
	for (int32 Index = 0; Index < Row.Stats.NumPhysical; ++Index)
		if (Row.Stats.Physical[Index].DispatchId == Scalars.DispatchId)
			Cell = &Row.Stats.Physical[Index];
	const bool bNewPhysical = Cell == nullptr;
	if (!Cell)
	{
		if (Row.Stats.NumPhysical == UE_ARRAY_COUNT(Row.Stats.Physical))
		{
			Row.Value.bMetadataOmitted = Row.Value.bWireBytesUnknown = true;
			AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
			if (FStatsGroup* Group = ResolveStats(Row.Stats.Group)) Group->bWireBytesUnknown = true;
			return {};
		}
		Cell = &Row.Stats.Physical[Row.Stats.NumPhysical++];
		Cell->DispatchId = Scalars.DispatchId;
		Cell->Group = Row.Stats.Group;
	}
	if (bDispatched ? Cell->bDispatchedSeen : Cell->bEndedSeen)
		return {Cell, FStatsPhysicalDecision::EKind::Duplicate};
	FStatsGroup* Group = ResolveStats(Cell->Group);
	check(Group);
	if (bDispatched)
	{
		Cell->bDispatchedSeen = true;
		const bool bClassify = Cell->Classification == EStatsClass::Pending;
		AccumulateStatsDispatched(*Group, Scalars, bNewPhysical, bClassify);
		if (bClassify)
		{
			switch (Scalars.GapKind)
			{
			case EVaRestTraceGap::None: Cell->Classification = EStatsClass::KnownNone; break;
			case EVaRestTraceGap::Backoff: Cell->Classification = EStatsClass::Retry; break;
			case EVaRestTraceGap::SessionRefresh: Cell->Classification = EStatsClass::AuthReplay; break;
			default: Cell->Classification = EStatsClass::FinalUnknown; break;
			}
		}
	}
	else
	{
		Cell->bEndedSeen = true;
		AccumulateStatsEnded(*Group, Scalars, bNewPhysical);
	}
	ObserveStatsFlags(Row);
	return {Cell, bNewPhysical ? FStatsPhysicalDecision::EKind::NewIdentity : FStatsPhysicalDecision::EKind::NewSameIdentityKind};
}
void FStore::CloseStats(FRow& Row, EStatsClosure Closure)
{
	if (Row.Key.Kind != ERowKeyKind::Http)
		return;
	for (int32 Index = 0; Index < Row.Stats.NumPhysical; ++Index)
	{
		auto& Cell = Row.Stats.Physical[Index];
		FStatsGroup* Group = ResolveStats(Cell.Group);
		check(Group);
		if (Cell.Classification == EStatsClass::Pending)
		{
			AddObservation(Group->UnknownDispatchClassification, 1, Group->bSaturated);
			Cell.Classification = EStatsClass::FinalUnknown;
		}
		if (!Cell.bEndedSeen)
			Group->bWireBytesUnknown = true;
	}
	if (Closure != EStatsClosure::Completed)
		ObserveStatsFlags(Row);
}
void FStore::ObserveStatsCompletion(FRow& Row, const FPacketFixed& Fixed)
{
	if (Row.Stats.bCompletedSeen)
	{
		CloseStats(Row, EStatsClosure::Completed);
		return;
	}
	ObserveStatsFlags(Row);
	CloseStats(Row, EStatsClosure::Completed);
	FStatsGroup* Group = ResolveStats(Row.Stats.Group);
	check(Group);
	Row.Stats.bCompletedSeen = true;
	Row.Stats.CompletedGroup = Row.Stats.Group;
	FStatsDurationSample Duration;
	if (Fixed.Scalars.Outcome == EVaRestTraceOutcome::Queued)
		Duration.Kind = FStatsDurationSample::EKind::ExcludedQueued;
	else if (!Row.bStatsStartObserved)
	{
		// A retained category has no numeric start timestamp. A new row's
		// default zero never certifies a duration after tombstone re-admission.
	}
	else if (Row.Stats.StartTime == EStatsStartTime::NonFinite || !FMath::IsFinite(Fixed.Header.Time))
		Duration.Kind = FStatsDurationSample::EKind::NonFinite;
	else if (Row.Stats.StartTime == EStatsStartTime::Known && Row.Value.bStartedAtKnown &&
		FMath::IsFinite(Row.Value.StartedAt) && Row.Value.StartedAt >= 0 && Fixed.Header.Time >= Row.Value.StartedAt)
	{
		Duration.Seconds = Fixed.Header.Time - Row.Value.StartedAt;
		Duration.Kind = FMath::IsFinite(Duration.Seconds) ? FStatsDurationSample::EKind::Finite : FStatsDurationSample::EKind::NonFinite;
	}
	AccumulateStatsCompleted(*Group, Fixed.Scalars, Duration);
	if (Fixed.Scalars.bFromCache && Fixed.Scalars.CacheLookup == EVaRestTraceCacheLookup::Stale && !Row.Stats.bStaleSeen)
	{
		Row.Stats.bStaleSeen = true;
		AddObservation(Group->Stale, 1, Group->bSaturated);
	}
	if (Row.Value.bPartial || Row.Value.bWireBytesUnknown || !LossWitness || !bLossWitnessBound || bLossDirty ||
		LossWitness->LossEpoch.load(std::memory_order_acquire) == MAX_uint64 ||
		LossWitness->LossEpoch.load(std::memory_order_acquire) != GenerationLossEpoch ||
		Row.Value.DispatchHistory == EVaRestInspectorDispatchHistory::Unknown ||
		(Row.Stats.NumPhysical == 0 && Row.Value.DispatchHistory != EVaRestInspectorDispatchHistory::KnownNeverDispatched))
		Group->bWireBytesUnknown = true;
}
void FStore::ObserveStatsNote(FRow& Row, const FPacketScalars& Scalars, bool bDuplicate)
{
	if (bDuplicate)
		return;
	FStatsGroup* Group = ResolveStats(Row.Stats.Group);
	check(Group);
	if (Scalars.NoteKind == EVaRestTraceNoteKind::RetryScheduled)
		AddObservation(Group->RetryScheduled, 1, Group->bSaturated);
	else if (Scalars.NoteKind == EVaRestTraceNoteKind::CacheRevalidated && !Row.Stats.bRevalidatedSeen)
	{
		Row.Stats.bRevalidatedSeen = true;
		AddObservation(Group->Revalidated, 1, Group->bSaturated);
	}
	else if (Scalars.NoteKind == EVaRestTraceNoteKind::CacheServedStale && !Row.Stats.bStaleSeen)
	{
		Row.Stats.bStaleSeen = true;
		AddObservation(Group->Stale, 1, Group->bSaturated);
	}
}
FStore::EAttachedBase FStore::PrepareAttachedBase(uint64 RequestId, bool& bNeedsStarted)
{
	bNeedsStarted = false;
	if (!Storage || RequestId == 0)
		return EAttachedBase::Refused;
	FRow* Row = Find(RequestId);
	if (!Row)
		Row = AdmitRow(RequestId, true);
	if (!Row)
		return EAttachedBase::Refused;
	if (Row->Value.bTerminalKnown || Row->Value.bSealed)
		return EAttachedBase::Terminal;
	Row->PresenceStamp = CurrentReconciliationStamp;
	Row->Evidence = ELivenessEvidence::Snapshot;
	Row->Value.bPartial = true;
	Row->Value.bPinned = true;
	Row->Value.EndState = EVaRestInspectorEndState::InFlight;
	bNeedsStarted = !Row->Started;
	Touch(*Row);
	return EAttachedBase::Mutable;
}
void FStore::AdoptAttachedPacket(uint64 RequestId, FStorePacketPtr&& Packet)
{
	FRow* Row = Find(RequestId);
	check(Row && Packet && !Row->Started);
	const FPacket& Data = Packet->Get();
	SetStartedScalars(*Row, Data.Fixed().Scalars);
	Row->Value.bInitiatorKnown = !Data.Text(EText::OwnerPath).IsEmpty() || !Data.Text(EText::ScriptObject).IsEmpty() ||
								 !Data.Text(EText::ScriptFunction).IsEmpty() || !Data.Text(EText::SourceFile).IsEmpty() ||
								 Data.Fixed().Scalars.ScriptCodeOffset != INDEX_NONE || Data.Fixed().Scalars.SourceLine != 0;
	Row->Value.bMetadataOmitted |= Data.Fixed().Header.bMetadataOmitted;
	if (Data.Fixed().Header.bMetadataOmitted)
		Row->Value.StartedHeadersState = EVaRestInspectorHeadersState::MetadataOmitted;
	else if (!Data.Headers().IsEmpty())
		Row->Value.StartedHeadersState = EVaRestInspectorHeadersState::Captured;
	Row->Started = MoveTemp(Packet);
	Touch(*Row);
}
void FStore::NoteAttachLoss(uint64 RequestId)
{
	Increment(State.AttachLosses);
	AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
	Increment(OrphanEpoch);
	if (FRow* Row = Find(RequestId))
	{
		Row->Value.bMetadataOmitted = true;
		Touch(*Row);
	}
}
bool FStore::ApplyAttachedStarted(const FVaRestTraceStarted& Borrowed, const FCapturePolicy& Policy,
	TSharedRef<FPendingAccount, ESPMode::ThreadSafe> Pending, FAllocationAdapter& Allocator)
{
	if (IsClearedScope(Borrowed.ScopeId)) return false;
	bool bNeedsStarted = false;
	const EAttachedBase Base = PrepareAttachedBase(Borrowed.RequestId, bNeedsStarted);
	if (Base == EAttachedBase::Refused)
		return false;
	if (Base == EAttachedBase::Terminal)
		return true;
	// Retain independently available scalar history even if optional text fails.
	FRow* Row = Find(Borrowed.RequestId);
	check(Row);
	Row->Value.ScopeId = Borrowed.ScopeId;
	Row->Value.ClientId = Borrowed.ClientId;
	Row->Value.bContextKnown = true;
	Row->Value.CurrentAttempt = Borrowed.CurrentAttempt;
	if (!Row->Value.bStartedAtKnown && FMath::IsFinite(Borrowed.StartedAt) && Borrowed.StartedAt >= 0)
	{
		Row->Value.StartedAt = Borrowed.StartedAt;
		Row->Value.bStartedAtKnown = true;
	}
	if (!Row->Value.bStartUtcKnown && Borrowed.StartUtc.GetTicks() != 0)
	{
		Row->Value.StartUtc = Borrowed.StartUtc;
		Row->Value.bStartUtcKnown = true;
	}
	if (Policy.bBodies && Borrowed.bExcerptPending && Row->Value.RequestExcerptState == EVaRestInspectorDetailState::Absent)
		Row->Value.RequestExcerptState = EVaRestInspectorDetailState::Pending;
	TCHAR StatsScratch[FNormalizedLimits::MaxStringChars + 1];
	FStatsKeyParts StatsParts;
	StatsParts.ScopeId = Borrowed.ScopeId;
	StatsParts.ClientId = Borrowed.ClientId;
	StatsParts.Endpoint = Borrowed.Endpoint;
	StatsParts.bContextKnown = true;
	StatsParts.Verb = FStringView(Borrowed.Verb);
	StatsParts.PathTemplate = FStringView(Borrowed.PathTemplate);
	StatsParts.Url = FStringView(Borrowed.Url);
	FStatsKeyView StatsKey;
	const bool bStatsKey = BuildStatsKey(StatsParts, MakeArrayView(StatsScratch), StatsKey);
	FPacketFixed StatsStarted;
	StatsStarted.Header.Kind = EVaRestTraceKind::Started;
	StatsStarted.Header.bSnapshot = true;
	StatsStarted.Scalars.StartedAt = Borrowed.StartedAt;
	ObserveStatsStarted(*Row, StatsStarted, bStatsKey ? &StatsKey : nullptr, true, false);
	Touch(*Row);
	FPacketScalars Observed;
	Observed.RequestId = Borrowed.RequestId;
	Observed.OriginalRequestId = Borrowed.QueueReplayOf.OriginalRequestId;
	FLinkSeed Link;
	if (InferObservedLink(EVaRestTraceKind::Started, Observed, FStringView(Borrowed.QueueReplayOf.QueueId), Link))
		TryAdmitLink(Link, {Row->IndexSlot, INDEX_NONE});
	if (!bNeedsStarted)
		return true;
	FPacketHeader Header;
	Header.bSnapshot = true;
	Header.Generation = Generation;
	Header.Time = Borrowed.StartedAt;
	FPacketLayout Layout;
	const EMeasure Measured = FPacketCodec::MeasureStarted(Borrowed, Header, Policy, Allocator, Layout);
	if (Measured == EMeasure::Unsupported)
	{
		NoteAttachLoss(Borrowed.RequestId);
		return false;
	}
	auto Ticket = FPendingTicket::Acquire(Pending, Layout.PendingCharge);
	if (!Ticket.IsSet())
	{
		NoteAttachLoss(Borrowed.RequestId);
		return false;
	}
	FPacket Packet = FPacketCodec::WriteStarted(Borrowed, Layout, MoveTemp(Ticket.GetValue()), Allocator);
	if (!Packet.IsValid())
	{
		NoteAttachLoss(Borrowed.RequestId);
		return false;
	}
	FStorePacketPtr Stored;
	if (!TakePacket(*Row, Packet, Stored))
	{
		NoteAttachLoss(Borrowed.RequestId);
		return false;
	}
	AdoptAttachedPacket(Borrowed.RequestId, MoveTemp(Stored));
	const FPacketFixed& Attached = Row->Started->Get().Fixed();
	FVaRestInspectorTimelineEntry Timeline;
	Timeline.Kind = Attached.Header.Kind;
	Timeline.Seq = Attached.Header.Seq;
	Timeline.Time = Attached.Header.Time;
	Timeline.Attempt = Attached.Scalars.Attempt;
	Timeline.DispatchId = Attached.Scalars.DispatchId;
	Timeline.DetailState = Attached.Header.bMetadataOmitted ?
		EVaRestInspectorDetailState::MetadataOmitted : EVaRestInspectorDetailState::Present;
	AppendTimeline(*Row, Timeline);
	if (Measured == EMeasure::ScalarOnly)
		NoteAttachLoss(Borrowed.RequestId);
	return true;
}
FStringView FStore::ScopeLabel(uint64 Id) const
{
 if (Id == 0) return TEXT("Process");
 if (Storage) for (int32 I=0;I<Storage->NumScopes;++I)
  if (Storage->Scopes[I].Id==Id) return FStringView(Storage->Scopes[I].Label,Storage->Scopes[I].Chars);
 return {};
}
bool FStore::IsClearedScope(uint64 Id) const
{
 if (Id && Storage) for (int32 I=0;I<Storage->NumScopes;++I)
  if (Storage->Scopes[I].Id==Id) return Storage->Scopes[I].bCleared;
 return false;
}
void FStore::ApplyScope(uint64 Id,bool Open,FStringView Label,bool Omitted,int32 PIEInstance,bool Editor)
{
 if (!Storage) return;
 if (!Id)
 {
  if (!Storage->bProcessObserved || Storage->bProcessOpen!=Open) { Storage->bProcessObserved=true; Storage->bProcessOpen=Open; Increment(RevisionValue); }
  return;
 }
 FScopeEntry* Entry=nullptr;
 for (int32 I=0;I<Storage->NumScopes;++I) if (Storage->Scopes[I].Id==Id) { Entry=&Storage->Scopes[I]; break; }
 if (!Entry)
 {
  if (Storage->NumScopes>=Storage->Plan.ScopeCapacity) { Increment(State.OmittedScopes); Increment(RevisionValue); return; }
  Entry=&Storage->Scopes[Storage->NumScopes++]; Entry->Id=Id; Entry->Session=Storage->PIESession;
 }
 // A closed label is frozen. Scope identities cannot reopen or be reused by the producer.
 if (Entry->Chars && !Entry->bOpen) return;
 Entry->bOpen=Open; Entry->bEditor=Editor; Entry->PIEInstance=PIEInstance;
 if (!Label.IsEmpty() && Label.GetData() && Label.Len()>0)
 {
  TCHAR Prefix[64]{};
  const int32 PrefixLen=PIEInstance==INDEX_NONE ? 0 : FCString::Snprintf(Prefix,UE_ARRAY_COUNT(Prefix),TEXT("PIE %llu / "),Entry->Session);
  Entry->Chars=int32(FMath::Min<int64>(128,int64(PrefixLen)+Label.Len()));
  const int32 P=FMath::Min(Entry->Chars,PrefixLen);
  if (P) FMemory::Memcpy(Entry->Label,Prefix,P*sizeof(TCHAR));
  if (Entry->Chars>P) FMemory::Memcpy(Entry->Label+P,Label.GetData(),(Entry->Chars-P)*sizeof(TCHAR));
  Entry->Label[Entry->Chars]=0;
  Omitted|=int64(PrefixLen)+Label.Len()>128;
 }
 if (Omitted) { Increment(State.OmittedScopes); AddObservation(State.MetadataOmitted,1,State.bLossCountersSaturated); }
 Increment(RevisionValue);
}
void FStore::BeginPIESession(bool Preserve)
{
 check(IsInGameThread() && !bEnumerating);
 if (!Storage) return;
 if (Storage->PIESession!=MAX_uint64) ++Storage->PIESession;
 if (Preserve) return;
 for (int32 S=0;S<Storage->NumScopes;++S)
 {
  auto& Scope=Storage->Scopes[S];
  if (Scope.bOpen || Scope.bEditor || Scope.PIEInstance==INDEX_NONE) continue;
  Scope.bCleared=true;
  ClearScope(Scope.Id);
 }
 Increment(RevisionValue);
}
void FStore::ClearScope(uint64 Id, TConstArrayView<FVaRestTraceStarted> LiveRequests, TConstArrayView<FVaRestTraceSocket> LiveSockets)
{
 check(IsInGameThread() && !bEnumerating); if (!Storage) return;
  for (int32 I=0;I<Storage->IndexCapacity;++I)
  {
   auto& Entry=Storage->Index[I];
   if (Entry.State!=FStorage::EIndexState::Occupied || !Entry.Row || !Entry.Row->Value.bContextKnown || Entry.Row->Value.ScopeId!=Id) continue;
   auto& Row=*Entry.Row;
   if (!CanReleaseWhole(Row))
   {
    Row.Value.bPinned=false; Row.Value.bPartial=true; Row.Value.EndState=EVaRestInspectorEndState::CaptureInterrupted;
    Row.Evidence=ELivenessEvidence::None; CloseStats(Row,EStatsClosure::AttachedAbsent);
   }
   const bool Live = Row.Key.Kind == ERowKeyKind::Socket ? LiveSockets.FindByPredicate([&](const auto& Socket) { return Socket.SocketId == Row.Key.Id; }) != nullptr : LiveRequests.FindByPredicate([&](const auto& Request) { return Request.RequestId == Row.Value.RequestId; }) != nullptr;
   RemoveEligibleRowNow(I, !Live, true);
  }
  for (int32 I=0;I<Storage->RetainedCapacity;++I)
  {
   auto& Entry=Storage->RetainedIds[I]; if (Entry.RequestId && Entry.ContextKnown && Entry.ScopeId==Id) { Entry.Cleared=true; Entry.Stats=FStatsCaptureState{}; }
  }
  for (const auto& Request:LiveRequests) if (Request.ScopeId==Id) ForgetRetainedKey(FRowKey(Request.RequestId));
  for (const auto& Socket:LiveSockets) if (Socket.ScopeId==Id) ForgetRetainedKey(FRowKey(ERowKeyKind::Socket,Socket.SocketId));
   for (int32 I=1;I<Storage->NumSocketStats;)
  {
   if (Storage->SocketStats[I].Value.bContextKnown && Storage->SocketStats[I].Value.ScopeId==Id)
   { --Storage->NumSocketStats; Storage->SocketStats[I]=Storage->SocketStats[Storage->NumSocketStats]; Storage->SocketStats[Storage->NumSocketStats]=FSocketStatsCell{}; }
   else ++I;
  }
 // Named groups have no remaining mutable row tokens in this scope. Overflow has unknown attribution and remains global.
  for (int32 I=0;I<Storage->Plan.StatsIndexCapacity;++I)
  {
   auto& Entry=Storage->StatsIndex[I]; const auto* Slot=Entry.Slot();
   if (Entry.State!=FStorage::EIndexState::Occupied || !Slot || Slot->Value.ScopeId!=Id) continue;
   if (Entry.FixedGroup) { Storage->FirstNamed.Key.Reset(); Storage->FirstNamed.Value={}; Storage->FirstNamed.IndexSlot=INDEX_NONE; Storage->bFirstNamedUsed=false; }
   Entry.Group.Reset(); Entry.FixedGroup=nullptr; Entry.State=FStorage::EIndexState::Deleted; --Storage->NumStatsGroups;
  }
 Increment(RevisionValue);
}
void FStore::ApplyClient(uint64 ClientId, uint64 ScopeId, bool bCreated, FStringView Label)
{
	if (!Storage)
		return;
	if (ClientId == 0)
	{
		Increment(State.OmittedClients);
		return;
	}
	const uint32 Mask = uint32(Storage->Plan.ClientLookupCapacity - 1);
	const uint32 Start = HashRequestId(ClientId);
	int32 LookupSlot = INDEX_NONE;
	FClientEntry* Entry = nullptr;
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Candidate = int32((Start + Offset) & Mask);
		auto& Lookup = Storage->ClientLookup[Candidate];
		if (Lookup.State == FStorage::EIndexState::Empty)
		{
			if (LookupSlot == INDEX_NONE)
				LookupSlot = Candidate;
			break;
		}
		if (Lookup.State == FStorage::EIndexState::Deleted)
		{
			if (LookupSlot == INDEX_NONE)
				LookupSlot = Candidate;
			continue;
		}
		if (Lookup.ClientId == ClientId)
		{
			Entry = &Storage->Clients[Lookup.ClientSlot];
			LookupSlot = Candidate;
			break;
		}
	}
	if (!Entry)
	{
		if (Storage->NumClients >= Storage->ClientCapacity || LookupSlot == INDEX_NONE)
		{
			Increment(State.OmittedClients);
			return;
		}
		const int32 ClientSlot = Storage->NumClients++;
		Entry = &Storage->Clients[ClientSlot];
		Entry->ClientId = ClientId;
		auto& Lookup = Storage->ClientLookup[LookupSlot];
		Lookup.State = FStorage::EIndexState::Occupied;
		Lookup.ClientId = ClientId;
		Lookup.ClientSlot = ClientSlot;
	}
	Entry->ScopeId = ScopeId;
	Entry->bCreated = bCreated;
	if (Label.IsEmpty() || (Entry->Label && FStringView(Entry->Label, Entry->Chars) == Label))
		return;
	if (Label.Len() < 0 || Label.Len() > FNormalizedLimits::MaxStringChars || (Label.Len() > 0 && !Label.GetData()))
	{
		Increment(State.OmittedClients);
		return;
	}
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const SIZE_T Request = (SIZE_T(Label.Len()) + 1) * sizeof(TCHAR);
	const auto Bound = Allocator.Bound(Request, alignof(TCHAR));
	if (!Bound.IsSet() || !MakeAdmissionRoom({0, int64(Bound.GetValue()), {}}))
	{
		Increment(State.OmittedClients);
		return;
	}
	auto Credit = FStoreCredit::Acquire(Budget, int64(Bound.GetValue()));
	if (!Credit.IsSet())
	{
		Increment(State.OmittedClients);
		return;
	}
	void* Memory = Allocator.AllocateReserved(Request, alignof(TCHAR), Bound.GetValue());
	if (!Memory)
	{
		Increment(State.OmittedClients);
		return;
	}
	FMemory::Memcpy(Memory, Label.GetData(), SIZE_T(Label.Len()) * sizeof(TCHAR));
	static_cast<TCHAR*>(Memory)[Label.Len()] = TCHAR(0);
	Allocator.Counters().TextBytesCopied.fetch_add(int64(Request));
	if (Entry->Label)
		Allocator.Free(Entry->Label);
	Entry->LabelCredit.Reset();
	Entry->LabelCredit = MoveTemp(Credit.GetValue());
	Entry->Label = static_cast<TCHAR*>(Memory);
	Entry->Chars = Label.Len();
}
bool FStore::ApplyAttached(const FVaRestTraceSnapshot& S,const FCapturePolicy& P,TSharedRef<FPendingAccount,ESPMode::ThreadSafe> A,FAllocationAdapter& V)
{ return ApplyAttachedAtWatermark(S,P,MoveTemp(A),V,LastConsumedMetadataOrdinal); }
bool FStore::ApplyAttached(const FVaRestTraceSnapshot& S,const FCapturePolicy& P,TSharedRef<FPendingAccount,ESPMode::ThreadSafe> A,FAllocationAdapter& V,uint64 W)
{ return ApplyAttachedAtWatermark(S,P,MoveTemp(A),V,W); }
bool FStore::ApplyAttachedAtWatermark(const FVaRestTraceSnapshot& Snapshot,const FCapturePolicy& Policy,TSharedRef<FPendingAccount,ESPMode::ThreadSafe> Pending,FAllocationAdapter& Allocator,uint64 BirthEligibilityWatermark)
{
	check(IsInGameThread());
	if (!Storage || bEnumerating)
		return false;
	if (Pending->Lifetime != Budget->Lifetime || &Allocator != &Budget->Lifetime->Allocator)
	{
		Increment(State.UnsupportedAllocator);
		return false;
	}
	RefreshLossWitness();
	if (CurrentReconciliationStamp == MAX_uint64)
	{
		ForEachRow([](FRow& Row) {
			if (!Row.Value.bSealed)
				Row.PresenceStamp = 0;
		});
		CurrentReconciliationStamp = 0;
	}
	++CurrentReconciliationStamp;
	for (const FVaRestTraceScope& Scope : Snapshot.Scopes)
		ApplyScope(Scope.ScopeId, Scope.bOpened, FStringView(Scope.Label), false, Scope.PIEInstance, Scope.bEditorScope);
	for (const FVaRestTraceClient& Client : Snapshot.Clients)
		ApplyClient(Client.ClientId, Client.ScopeId, Client.bCreated, FStringView(Client.DisplayName));
	for (const FVaRestTraceStarted& Borrowed : Snapshot.InFlight)
		ApplyAttachedStarted(Borrowed, Policy, Pending, Allocator);
	ApplySocketSnapshot(Snapshot, Policy, Pending, Allocator);
	ForEachRow([&](FRow& Row) {
		if (Row.Value.bTerminalKnown || Row.Value.bSealed || Row.Value.BirthMetadataOrdinal > BirthEligibilityWatermark || Row.PresenceStamp == CurrentReconciliationStamp)
			return;
		if (Row.Value.bPinned)
			Increment(State.InterruptedRows);
		Row.Value.bPinned = false;
		Row.Value.bPartial = true;
		Row.Value.EndState = EVaRestInspectorEndState::CaptureInterrupted;
		Row.Evidence = ELivenessEvidence::None;
		if (Row.Value.RequestExcerptState == EVaRestInspectorDetailState::Pending)
			Row.Value.RequestExcerptState = EVaRestInspectorDetailState::CaptureStopped;
		for (int32 Dispatch = 0; Dispatch < Row.NumDispatches; ++Dispatch)
			if (Row.Dispatches[Dispatch]->ResponseExcerptState == EVaRestInspectorDetailState::Pending)
				Row.Dispatches[Dispatch]->ResponseExcerptState = EVaRestInspectorDetailState::CaptureStopped;
		CloseStats(Row, EStatsClosure::AttachedAbsent);
		CompleteMutation(Row);
	});
	return true;
}
FDispatchSlot* FStore::FindDispatch(FRow& Row, const FPacketScalars& Scalars) const
{
	// Attempt is a retry label; multiple physical dispatches can share it.
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
		if (Row.Dispatches[Index]->DispatchId == Scalars.DispatchId)
			return Row.Dispatches[Index].Get();
	return nullptr;
}
FDispatchSlot* FStore::AdmitDispatch(FRow& Row, const FPacketScalars& Scalars)
{
	if (Row.NumDispatches == UE_ARRAY_COUNT(Row.Dispatches))
		return nullptr;
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const auto Bound = Allocator.Bound(sizeof(FDispatchSlot), alignof(FDispatchSlot));
	if (!Bound.IsSet() || Bound.GetValue() > SIZE_T(MAX_int64))
		return nullptr;
	if (!MakeAdmissionRoom({0, int64(Bound.GetValue()), {Row.IndexSlot, INDEX_NONE}}))
		return nullptr;
	auto Credit = FStoreCredit::Acquire(Budget, int64(Bound.GetValue()));
	if (!Credit.IsSet())
		return nullptr;
	void* Memory = Allocator.AllocateReserved(sizeof(FDispatchSlot), alignof(FDispatchSlot), Bound.GetValue());
	if (!Memory)
		return nullptr;
	auto* Slot = new (Memory) FDispatchSlot(MoveTemp(Credit.GetValue()));
	Slot->DispatchId = Scalars.DispatchId;
	Slot->Attempt = Scalars.Attempt;
	Row.Dispatches[Row.NumDispatches++].Reset(Slot);
	return Slot;
}
void FStore::ApplyPhysical(FRow& Row, FPacket& Packet)
{
	const FPacketFixed& Fixed = Packet.Fixed();
	const bool bDispatched = Fixed.Header.Kind == EVaRestTraceKind::AttemptDispatched;
	FDispatchSlot* Slot = FindDispatch(Row, Fixed.Scalars);
	if (Slot && (bDispatched ? Slot->bHasDispatched : Slot->bHasEnded))
		return;
	if (bDispatched)
	{
		Row.Value.DispatchHistory = EVaRestInspectorDispatchHistory::Dispatched;
		AddObservation(Row.Value.ObservedDispatches, 1, Row.Value.bCountersSaturated);
		Row.Value.CurrentAttempt = FMath::Max(Row.Value.CurrentAttempt, Fixed.Scalars.Attempt);
	}
	else
	{
		AddObservation(Row.Value.ObservedEnds, 1, Row.Value.bCountersSaturated);
		AddWire(Row.Value.WireBytesUp, Fixed.Scalars.BytesUp, Row.Value);
		AddWire(Row.Value.WireBytesDown, Fixed.Scalars.BytesDown, Row.Value);
	}
	if (!Slot)
		Slot = AdmitDispatch(Row, Fixed.Scalars);
	if (!Slot)
	{
		AddObservation(bDispatched ? Row.Value.OmittedDispatches : Row.Value.OmittedEnds, 1, Row.Value.bCountersSaturated);
		Row.Value.bMetadataOmitted = true;
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		if (bDispatched)
			Row.PreviousDispatchSlot = INDEX_NONE;
		return;
	}
	if (bDispatched)
	{
		// Copy current identity and raw scalars before either sharing an old
		// header backing or moving this packet into a new immutable owner.
		Slot->DispatchedFixed = ScalarCopy(Fixed);
		Slot->bHasDispatched = true;
		Slot->Attempt = Fixed.Scalars.Attempt;
		if (Fixed.Header.bMetadataOmitted)
			Slot->HeadersState = EVaRestInspectorHeadersState::MetadataOmitted;
		else if (!Packet.Headers().IsEmpty())
		{
			const FDispatchSlot* Previous = Row.PreviousDispatchSlot != INDEX_NONE ? Row.Dispatches[Row.PreviousDispatchSlot].Get() : nullptr;
			if (Previous && Previous->HeadersState == EVaRestInspectorHeadersState::Captured && Previous->Headers && Previous->Headers->Matches(Packet))
				Slot->Headers = Previous->Headers;
			else if (!TakeHeader(Row, Packet, Slot->Headers))
			{
				Slot->HeadersState = EVaRestInspectorHeadersState::MetadataOmitted;
				Slot->DispatchedFixed.Header.bMetadataOmitted = true;
				Row.Value.bMetadataOmitted = true;
				AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
			}
			if (Slot->Headers)
				Slot->HeadersState = EVaRestInspectorHeadersState::Captured;
		}
		// Unknown/omitted observations are barriers, never evidence that a
		// previously captured set remains current.
		Row.PreviousDispatchSlot = INDEX_NONE;
		if (Slot->HeadersState == EVaRestInspectorHeadersState::Captured)
			for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
				if (Row.Dispatches[Index].Get() == Slot)
					Row.PreviousDispatchSlot = Index;
	}
	else
	{
		Slot->EndedFixed = ScalarCopy(Fixed);
		Slot->bHasEnded = true;
		if (!Slot->bHasDispatched)
			Slot->Attempt = Fixed.Scalars.Attempt;
		if (Fixed.Scalars.bExcerptPending && Slot->ResponseExcerptState == EVaRestInspectorDetailState::Absent)
			Slot->ResponseExcerptState = EVaRestInspectorDetailState::Pending;
		if (!TakePacket(Row, Packet, Slot->Ended))
		{
			Slot->EndedFixed.Header.bMetadataOmitted = true;
			Row.Value.bMetadataOmitted = true;
			AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		}
	}
}
FStore::EExcerptApplication FStore::ApplyExcerpt(FRow& Row, FPacket& Packet, EVaRestInspectorDetailState& OutDetail)
{
	OutDetail = EVaRestInspectorDetailState::Absent;
	if (Row.Value.bSealed)
		return EExcerptApplication::Ignored;
	const FPacketScalars Scalars = Packet.Fixed().Scalars;
	FStorePacketPtr* Destination = &Row.RequestExcerpt;
	EVaRestInspectorDetailState* Detail = &Row.Value.RequestExcerptState;
	if (Scalars.Owner == EVaRestTraceExcerptOwner::Response)
	{
		FDispatchSlot* Slot = FindDispatch(Row, Scalars);
		if (!Slot)
		{
			if (Row.Value.bTerminalKnown)
				return EExcerptApplication::Ignored;
			Slot = AdmitDispatch(Row, Scalars);
		}
		if (!Slot)
		{
			AddObservation(Row.Value.OmittedExcerpts, 1, Row.Value.bCountersSaturated);
			Row.Value.bMetadataOmitted = true;
			AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
			OutDetail = EVaRestInspectorDetailState::MetadataOmitted;
			return EExcerptApplication::Refused;
		}
		Destination = &Slot->ResponseExcerpt;
		Detail = &Slot->ResponseExcerptState;
	}
	if (*Destination || (*Detail != EVaRestInspectorDetailState::Absent && *Detail != EVaRestInspectorDetailState::Pending) ||
		(Row.Value.bTerminalKnown && *Detail != EVaRestInspectorDetailState::Pending))
		return EExcerptApplication::Ignored;
	FStorePacketPtr Candidate;
	if (!TakePacket(Row, Packet, Candidate))
	{
		AddObservation(Row.Value.OmittedExcerpts, 1, Row.Value.bCountersSaturated);
		Row.Value.bMetadataOmitted = true;
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		OutDetail = EVaRestInspectorDetailState::MetadataOmitted;
		return EExcerptApplication::Refused;
	}
	*Destination = MoveTemp(Candidate);
	switch (Scalars.Skip)
	{
	case EVaRestExcerptSkip::None: *Detail = EVaRestInspectorDetailState::Present; break;
	case EVaRestExcerptSkip::Backlog: *Detail = EVaRestInspectorDetailState::Backlog; break;
	case EVaRestExcerptSkip::Disabled: *Detail = EVaRestInspectorDetailState::CaptureStopped; break;
	case EVaRestExcerptSkip::Discarded: *Detail = EVaRestInspectorDetailState::Discarded; break;
	}
	OutDetail = *Detail;
	return EExcerptApplication::Resolved;
}
void FStore::ApplyCompletion(FRow& Row, FPacket& Packet)
{
	check(!Row.Value.bActualCompletionObserved && !Row.Value.bTerminalKnown && !Row.Completed);
	Row.CompletionFixed = ScalarCopy(Packet.Fixed());
	const FPacketScalars& Scalars = Row.CompletionFixed.Scalars;
	Row.Value.bActualCompletionObserved = true;
	Row.Value.bTerminalKnown = true;
	Row.Value.bPinned = false;
	// Keep even a nonfinite receipt unknown. Only the first real completion
	// reaches this path; source absence/attachment never creates this evidence.
	Row.Value.CompletedObservedAt = ReceiptNow();
	Row.Value.CompletedAt = Row.CompletionFixed.Header.Time;
	Row.Value.FinalStatus = Scalars.Status;
	Row.Value.FinalBodyBytes = Scalars.DeliveredBodyBytes;
	Row.Value.FinalStorage = Scalars.Storage;
	Row.Value.DecodeStartAt = Scalars.DecodeStartAt;
	Row.Value.DecodeEndAt = Scalars.DecodeEndAt;
	Row.Value.FinalPreviewState = Scalars.bFromCache ? EVaRestInspectorDetailState::NoProducer : EVaRestInspectorDetailState::Absent;
	// Completed has no final DispatchId. Physical Ended metadata and excerpts
	// remain in their own slots; neither status nor arrival proves selection.
	switch (Scalars.Outcome)
	{
	case EVaRestTraceOutcome::Success: Row.Value.EndState = EVaRestInspectorEndState::Success; break;
	case EVaRestTraceOutcome::Error: Row.Value.EndState = EVaRestInspectorEndState::Error; break;
	case EVaRestTraceOutcome::Queued: Row.Value.EndState = EVaRestInspectorEndState::Queued; break;
	case EVaRestTraceOutcome::Canceled: Row.Value.EndState = EVaRestInspectorEndState::Canceled; break;
	}
	Row.Value.CompletedMetadataState = Row.CompletionFixed.Header.bMetadataOmitted ?
		EVaRestInspectorDetailState::MetadataOmitted : EVaRestInspectorDetailState::Present;
	if (!TakePacket(Row, Packet, Row.Completed))
	{
		Row.Value.CompletedMetadataState = EVaRestInspectorDetailState::MetadataOmitted;
		Row.Value.bMetadataOmitted = true;
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
	}
	// The fallback never contains slices, even when the admitted full owner
	// has text. Its metadata is always unavailable without that separate owner.
	Row.CompletionFixed.Header.bMetadataOmitted = true;
}
bool FStore::HasPendingExcerpt(const FRow& Row)
{
	if (Row.Value.Kind == EVaRestInspectorRecordKind::Socket) return Row.SocketPendingFrames > 0;
	if (Row.Value.RequestExcerptState == EVaRestInspectorDetailState::Pending)
		return true;
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
		if (Row.Dispatches[Index]->ResponseExcerptState == EVaRestInspectorDetailState::Pending)
			return true;
	return false;
}
bool FStore::CanSeal(const FRow& Row)
{
	return Row.Value.bTerminalKnown && !HasPendingExcerpt(Row);
}
bool FStore::ShouldShareRow(const FRow& Row)
{
	return Row.Value.bSealed && Row.Value.Kind != EVaRestInspectorRecordKind::Socket;
}
void FStore::CompleteMutation(FRow& Row)
{
	if (Row.Value.bSealed)
		return;
	const bool bSeal = CanSeal(Row);
	if (bSeal)
	{
		// Every sealing route observes real loss before history becomes immutable.
		// Sticky dirty makes subsequent refreshes allocation-free constant work.
		RefreshLossWitness();
		RemoveDeadline(Row);
	}
	Touch(Row);
	if (bSeal)
		Row.Value.bSealed = true;
}
void FStore::AddDeadline(FRow& Row)
{
	if (Row.DeadlineIndex != INDEX_NONE)
		return;
	check(Storage && Row.IndexSlot >= 0 && Row.IndexSlot < Storage->IndexCapacity && Storage->NumDeadline < Storage->MaxRows);
	check(Storage->Index[Row.IndexSlot].Row.Get() == &Row);
	double Due = std::numeric_limits<double>::infinity();
	if (Row.Value.Kind == EVaRestInspectorRecordKind::Socket)
	{
		for (int32 I = 0; I < Row.SocketFrames.Num(); ++I) if (Row.SocketFrames.At(I).State == EVaRestInspectorDetailState::Pending)
			Due = FMath::Min(Due, Row.SocketFrames.At(I).Due);
	}
	else if (FMath::IsFinite(Row.Value.CompletedObservedAt))
	{
		const double Candidate = Row.Value.CompletedObservedAt + 5.0;
		if (FMath::IsFinite(Candidate))
			Due = Candidate;
	}
	int32 Position = Storage->NumDeadline++;
	Storage->DeadlineHeap[Position] = {Due, Row.IndexSlot};
	Row.DeadlineIndex = Position;
	auto SetPosition = [&](int32 Index) {
		FRow* Other = Storage->Index[Storage->DeadlineHeap[Index].IndexSlot].Row.Get();
		check(Other);
		Other->DeadlineIndex = Index;
	};
	while (Position > 0)
	{
		const int32 Parent = (Position - 1) / 2;
		if (!(Storage->DeadlineHeap[Position].Due < Storage->DeadlineHeap[Parent].Due))
			break;
		const auto Temporary = Storage->DeadlineHeap[Parent];
		Storage->DeadlineHeap[Parent] = Storage->DeadlineHeap[Position];
		Storage->DeadlineHeap[Position] = Temporary;
		SetPosition(Parent);
		SetPosition(Position);
		Position = Parent;
	}
}
void FStore::RemoveDeadline(FRow& Row)
{
	const int32 Removed = Row.DeadlineIndex;
	if (Removed == INDEX_NONE)
		return;
	check(Storage && Removed >= 0 && Removed < Storage->NumDeadline && Row.IndexSlot >= 0 && !Row.Value.bSealed);
	const int32 Last = Storage->NumDeadline - 1;
	Row.DeadlineIndex = INDEX_NONE;
	if (Removed != Last)
	{
		Storage->DeadlineHeap[Removed] = Storage->DeadlineHeap[Last];
		FRow* Moved = Storage->Index[Storage->DeadlineHeap[Removed].IndexSlot].Row.Get();
		check(Moved);
		Moved->DeadlineIndex = Removed;
	}
	Storage->NumDeadline = Last;
	if (Removed == Last)
		return;
	auto SetPosition = [&](int32 Index) {
		FRow* Other = Storage->Index[Storage->DeadlineHeap[Index].IndexSlot].Row.Get();
		check(Other);
		Other->DeadlineIndex = Index;
	};
	auto SwapEntries = [&](int32 Left, int32 Right) {
		const auto Temporary = Storage->DeadlineHeap[Left];
		Storage->DeadlineHeap[Left] = Storage->DeadlineHeap[Right];
		Storage->DeadlineHeap[Right] = Temporary;
		SetPosition(Left);
		SetPosition(Right);
	};
	int32 Position = Removed;
	while (Position > 0)
	{
		const int32 Parent = (Position - 1) / 2;
		if (!(Storage->DeadlineHeap[Position].Due < Storage->DeadlineHeap[Parent].Due))
			break;
		SwapEntries(Position, Parent);
		Position = Parent;
	}
	while (true)
	{
		const int32 Left = Position * 2 + 1;
		if (Left >= Storage->NumDeadline)
			break;
		const int32 Right = Left + 1;
		int32 Smallest = Left;
		if (Right < Storage->NumDeadline && Storage->DeadlineHeap[Right].Due < Storage->DeadlineHeap[Left].Due)
			Smallest = Right;
		if (!(Storage->DeadlineHeap[Smallest].Due < Storage->DeadlineHeap[Position].Due))
			break;
		SwapEntries(Position, Smallest);
		Position = Smallest;
	}
}
int32 FStore::ExpirePendingExcerpts()
{
	check(IsInGameThread());
	if (!Storage)
		return 0;
	if (bEnumerating)
	{
		bExpiryPending = true;
		return 0;
	}
	const double Now = ReceiptNow();
	if (!FMath::IsFinite(Now))
		return 0;
	int32 Expired = 0;
	while (Storage->NumDeadline > 0 && Expired < 256)
	{
		const auto Next = Storage->DeadlineHeap[0];
		if (!FMath::IsFinite(Next.Due) || Now < Next.Due)
			break;
		FRow* Row = Storage->Index[Next.IndexSlot].Row.Get();
		check(Row && Row->DeadlineIndex == 0);
		RemoveDeadline(*Row);
		if (Row->Value.Kind == EVaRestInspectorRecordKind::Socket)
		{
			bool Changed = false;
			for (int32 I=0;I<Row->SocketFrames.Num();++I)
			{
				auto& Frame=Row->SocketFrames.At(I);
				if (Frame.State==EVaRestInspectorDetailState::Pending && Frame.Due<=Now) { Frame.State=EVaRestInspectorDetailState::TimedOut; check(Row->SocketPendingFrames>0); --Row->SocketPendingFrames; Changed=true; }
			}
			if (Changed) CompleteMutation(*Row);
			UpdateSocketDeadline(*Row); ++Expired; continue;
		}
		bool bChanged = false;
		if (Row->Value.RequestExcerptState == EVaRestInspectorDetailState::Pending)
		{
			Row->Value.RequestExcerptState = EVaRestInspectorDetailState::TimedOut;
			bChanged = true;
		}
		for (int32 Index = 0; Index < Row->NumDispatches; ++Index)
			if (Row->Dispatches[Index]->ResponseExcerptState == EVaRestInspectorDetailState::Pending)
			{
				Row->Dispatches[Index]->ResponseExcerptState = EVaRestInspectorDetailState::TimedOut;
				bChanged = true;
			}
		check(bChanged);
		CompleteMutation(*Row);
		++Expired;
	}
	return Expired;
}
void FStore::InterruptOpenRows()
{
 check(IsInGameThread());
 if (bEnumerating) { bInterruptPending=true; return; }
 ForEachRow([&](FRow& Row) {
  if (Row.Value.bSealed || Row.Value.bTerminalKnown || (!Row.Value.bPinned && Row.Value.EndState==EVaRestInspectorEndState::CaptureInterrupted && !HasPendingExcerpt(Row))) return;
  if (Row.Value.bPinned) Increment(State.InterruptedRows);
  if (Row.Value.Kind==EVaRestInspectorRecordKind::Socket)
  {
   for (int32 I=0;I<Row.SocketFrames.Num();++I) if (Row.SocketFrames.At(I).State==EVaRestInspectorDetailState::Pending) Row.SocketFrames.At(I).State=EVaRestInspectorDetailState::CaptureStopped;
   Row.SocketPendingFrames=0; RemoveDeadline(Row);
  }
  Row.Value.bPinned=false; Row.Value.bPartial=true; Row.Value.EndState=EVaRestInspectorEndState::CaptureInterrupted; Row.Evidence=ELivenessEvidence::None;
  if (Row.Value.RequestExcerptState==EVaRestInspectorDetailState::Pending) Row.Value.RequestExcerptState=EVaRestInspectorDetailState::CaptureStopped;
  for (int32 N=0;N<Row.NumDispatches;++N) if (Row.Dispatches[N]->ResponseExcerptState==EVaRestInspectorDetailState::Pending) Row.Dispatches[N]->ResponseExcerptState=EVaRestInspectorDetailState::CaptureStopped;
  CloseStats(Row,EStatsClosure::AttachedAbsent);
  CompleteMutation(Row);
 });
}
void FStore::StopPendingExcerpts()
{
	check(IsInGameThread());
	if (bEnumerating)
	{
		bStopPending = true;
		return;
	}
	if (!Storage)
		return;
	ForEachRow([this](FRow& Row) {
		if (Row.Value.Kind==EVaRestInspectorRecordKind::Socket)
		{
			const bool Changed=Row.SocketPendingFrames>0;
			for (int32 I=0;I<Row.SocketFrames.Num();++I) if (Row.SocketFrames.At(I).State==EVaRestInspectorDetailState::Pending) Row.SocketFrames.At(I).State=EVaRestInspectorDetailState::CaptureStopped;
			Row.SocketPendingFrames=0; RemoveDeadline(Row); if (Changed) CompleteMutation(Row); return;
		}
		bool bChanged = false;
		if (Row.Value.RequestExcerptState == EVaRestInspectorDetailState::Pending)
		{
			Row.Value.RequestExcerptState = EVaRestInspectorDetailState::CaptureStopped;
			bChanged = true;
		}
		for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
			if (Row.Dispatches[Index]->ResponseExcerptState == EVaRestInspectorDetailState::Pending)
			{
				Row.Dispatches[Index]->ResponseExcerptState = EVaRestInspectorDetailState::CaptureStopped;
				bChanged = true;
			}
		if (bChanged)
			CompleteMutation(Row);
	});
}
int32 FStore::IndexCapacity() const
{
	return Storage ? Storage->IndexCapacity : 0;
}
int32 FStore::RetainedIdCapacity() const
{
	return Storage ? Storage->RetainedCapacity : 0;
}
bool FStore::EnsureNoteStorage(FRow& Row)
{
	if (Row.Notes.IsAllocated())
		return true;
	const FStoreBlockMeasure Measure = MeasureStoreBlock<FNoteEntry>(*Budget, FNormalizedLimits::NoteSlots);
	return Measure.bSupported && MakeAdmissionRoom({0, Measure.Bytes, {Row.IndexSlot, INDEX_NONE}}) && Row.Notes.Allocate(Budget, FNormalizedLimits::NoteSlots);
}
bool FStore::EnsureTimelineStorage(FRow& Row)
{
	if (Row.Timeline.IsAllocated())
		return true;
	const FStoreBlockMeasure Measure = MeasureStoreBlock<FTimelineSlot>(*Budget, FNormalizedLimits::TimelineSlots);
	return Measure.bSupported && MakeAdmissionRoom({0, Measure.Bytes, {Row.IndexSlot, INDEX_NONE}}) && Row.Timeline.Allocate(Budget, FNormalizedLimits::TimelineSlots);
}
void FStore::InvalidateNoteTimeline(FRow& Row, uint64 NoteSerial)
{
	check(NoteSerial != 0);
	for (int32 Index = 0; Index < Row.NumTimeline; ++Index)
	{
		auto& Slot = Row.Timeline[(Row.TimelineHead + Index) % FNormalizedLimits::TimelineSlots];
		if (Slot.NoteSerial == NoteSerial)
		{
			Slot.Value.DetailState = EVaRestInspectorDetailState::Evicted;
			Slot.NoteSerial = 0;
		}
	}
}
EVaRestInspectorDetailState FStore::ApplyNote(FRow& Row, FPacket& Packet, uint64& OutNoteSerial)
{
	OutNoteSerial = 0;
	const auto Omit = [&] {
		AddObservation(Row.Value.OmittedNotes, 1, Row.Value.bCountersSaturated);
		Row.Value.bMetadataOmitted = true;
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return EVaRestInspectorDetailState::MetadataOmitted;
	};
	// Private association serials must never wrap into a still-retained slot.
	if (Row.NextNoteSerial == MAX_uint64)
	{
		Row.Value.bCountersSaturated = true;
		return Omit();
	}
	if (!EnsureNoteStorage(Row))
		return Omit();
	const bool bMetadataOmitted = Packet.Fixed().Header.bMetadataOmitted;
	FStorePacketPtr Candidate;
	// Pending, the candidate and every old note remain fully charged during
	// admission. A failed candidate cannot displace any existing history.
	if (!TakePacket(Row, Packet, Candidate))
		return Omit();
	int32 Destination = (Row.NoteHead + Row.NumNotes) % FNormalizedLimits::NoteSlots;
	if (Row.NumNotes == FNormalizedLimits::NoteSlots)
	{
		Destination = Row.NoteHead;
		auto& Old = Row.Notes[Destination];
		InvalidateNoteTimeline(Row, Old.Serial);
		if (Row.Value.Kind == EVaRestInspectorRecordKind::Socket) ArchiveSocketChannel(Row,Old.Serial,Old.Owner);
		Old.Owner.Reset(); // Packet/backing/wrapper free before their credit.
		Old.Serial = 0;
		Row.NoteHead = (Row.NoteHead + 1) % FNormalizedLimits::NoteSlots;
		AddObservation(Row.Value.OmittedNotes, 1, Row.Value.bCountersSaturated);
		Row.Value.bMetadataOmitted = true;
	}
	else
		++Row.NumNotes;
	auto& Entry = Row.Notes[Destination];
	check(!Entry.Owner);
	Entry.Owner = MoveTemp(Candidate);
	Entry.Serial = ++Row.NextNoteSerial;
	OutNoteSerial = Entry.Serial;
	return bMetadataOmitted ? EVaRestInspectorDetailState::MetadataOmitted : EVaRestInspectorDetailState::Present;
}
void FStore::AppendTimeline(FRow& Row, const FVaRestInspectorTimelineEntry& Entry, uint64 NoteSerial)
{
	if (!EnsureTimelineStorage(Row))
	{
		AddObservation(Row.Value.OmittedTimeline, 1, Row.Value.bCountersSaturated);
		Row.Value.bMetadataOmitted = true;
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return;
	}
	int32 Destination = (Row.TimelineHead + Row.NumTimeline) % FNormalizedLimits::TimelineSlots;
	if (Row.NumTimeline == FNormalizedLimits::TimelineSlots)
	{
		Destination = Row.TimelineHead;
		Row.TimelineHead = (Row.TimelineHead + 1) % FNormalizedLimits::TimelineSlots;
		AddObservation(Row.Value.OmittedTimeline, 1, Row.Value.bCountersSaturated);
		Row.Value.bMetadataOmitted = true;
	}
	else
		++Row.NumTimeline;
	Row.Timeline[Destination].Value = Entry;
	Row.Timeline[Destination].NoteSerial = NoteSerial;
}
bool FStorePacketOwner::TryCompactStarted(const FStorePacketOwner& Source, uint64 ExpectedRequestId,
	TRefCountPtr<FBudgetAccount> Budget, FAllocationAdapter& Allocator, FStorePacketPtr& Out)
{
	if (Out.IsValid() || !Budget || !Budget->Lifetime || &Budget->Lifetime->Allocator != &Allocator ||
		Source.Data.Allocator != &Allocator || Source.Data.Pending.IsValid() || !Source.Data.IsValid() ||
		Source.Data.Fixed().Header.Kind != EVaRestTraceKind::Started || Source.Data.Fixed().Header.Source != EVaRestTraceSource::Http ||
		Source.Data.Fixed().Scalars.RequestId != ExpectedRequestId || Source.Data.Fixed().Warnings.Count != 0 ||
		Source.Data.ExcerptOwner || Source.Data.Fixed().Headers.Count == 0)
	{
		return false;
	}
	int64 Cursor = int64(Align(sizeof(FPacketFixed), alignof(TCHAR)));
	for (int32 Index = 0; Index < static_cast<int32>(EText::Count); ++Index)
	{
		const FTextSlice Slice = Source.Data.Fixed().Text[Index];
		if (!Slice.Chars)
			continue;
		if (Slice.Offset % alignof(TCHAR) != 0 || uint64(Slice.Offset) + (uint64(Slice.Chars) + 1) * sizeof(TCHAR) > uint64(Source.Data.BackingRequest)
			|| !AddChecked(Cursor, (int64(Slice.Chars) + 1) * sizeof(TCHAR), FNormalizedLimits::MaxMetadataBytes))
		{
			return false;
		}
	}
	const auto BackingBound = Allocator.Bound(SIZE_T(Cursor), alignof(FPacketFixed));
	const auto WrapperBound = Allocator.Bound(sizeof(FStorePacketOwner), alignof(FStorePacketOwner));
	const auto OldCharge = Charge(Source.Data, Allocator);
	if (!BackingBound.IsSet() || !WrapperBound.IsSet() || !OldCharge.IsSet())
		return false;
	int64 NewCharge = int64(BackingBound.GetValue());
	if (!AddChecked(NewCharge, int64(WrapperBound.GetValue()), MAX_int64) || NewCharge >= OldCharge.GetValue())
		return false;
	auto Reservation = FStoreCredit::Acquire(Budget, NewCharge);
	if (!Reservation.IsSet())
		return false;
	void* WrapperMemory = Allocator.AllocateReserved(sizeof(FStorePacketOwner), alignof(FStorePacketOwner), WrapperBound.GetValue());
	if (!WrapperMemory)
		return false;
	FStorePacketPtr Candidate(new (WrapperMemory) FStorePacketOwner(MoveTemp(Reservation.GetValue()), FPacket(), Allocator));
	void* BackingMemory = Allocator.AllocateReserved(SIZE_T(Cursor), alignof(FPacketFixed), BackingBound.GetValue());
	if (!BackingMemory)
		return false;
	Candidate->Data.Allocator = &Allocator;
	Candidate->Data.Backing = BackingMemory;
	Candidate->Data.BackingCapacity = BackingBound.GetValue();
	Candidate->Data.BackingRequest = SIZE_T(Cursor);
	new (BackingMemory) FPacketFixed(Source.Data.Fixed());
	auto& Fixed = *static_cast<FPacketFixed*>(BackingMemory);
	Fixed.Headers = {};
	Fixed.Warnings = {};
	Fixed.Protocols = {};
	for (FTextSlice& Slice : Fixed.Text)
		Slice = {};
	int64 WriteCursor = int64(Align(sizeof(FPacketFixed), alignof(TCHAR)));
	for (int32 Index = 0; Index < static_cast<int32>(EText::Count); ++Index)
	{
		const FTextSlice SourceSlice = Source.Data.Fixed().Text[Index];
		if (!SourceSlice.Chars)
			continue;
		const uint8* SourceText = static_cast<const uint8*>(Source.Data.Backing) + SourceSlice.Offset;
		uint8* Destination = static_cast<uint8*>(BackingMemory) + WriteCursor;
		const SIZE_T Bytes = SIZE_T(SourceSlice.Chars) * sizeof(TCHAR);
		FMemory::Memcpy(Destination, SourceText, Bytes);
		*reinterpret_cast<TCHAR*>(Destination + Bytes) = TCHAR(0);
		Fixed.Text[Index] = {uint32(WriteCursor), SourceSlice.Chars};
		WriteCursor += int64(Bytes + sizeof(TCHAR));
		Allocator.Counters().TextBytesCopied.fetch_add(int64(Bytes + sizeof(TCHAR)));
	}
	check(WriteCursor == Cursor);
	Out = MoveTemp(Candidate);
	return true;
}
bool FStore::TrimPinnedDetails(FRow& Row)
{
	if (!Row.Value.bPinned || Row.Value.bSealed || Row.Value.DispatchHistory != EVaRestInspectorDispatchHistory::KnownNeverDispatched)
		return false;
	bool bChanged = false;
	if (Row.RequestExcerpt && Row.Value.RequestExcerptState != EVaRestInspectorDetailState::Pending)
	{
		Row.RequestExcerpt.Reset();
		Row.Value.RequestExcerptState = EVaRestInspectorDetailState::Evicted;
		bChanged = true;
	}
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
	{
		FDispatchSlot& Slot = *Row.Dispatches[Index];
		if (Slot.ResponseExcerpt && Slot.ResponseExcerptState != EVaRestInspectorDetailState::Pending)
		{
			Slot.ResponseExcerpt.Reset();
			Slot.ResponseExcerptState = EVaRestInspectorDetailState::Evicted;
			bChanged = true;
		}
	}
	if (Row.Started && Row.Value.StartedHeadersState == EVaRestInspectorHeadersState::Captured)
	{
		FStorePacketPtr Compacted;
		if (FStorePacketOwner::TryCompactStarted(*Row.Started, Row.Value.RequestId, Budget, Budget->Lifetime->Allocator, Compacted))
		{
			Row.Started = MoveTemp(Compacted);
			Row.Value.StartedHeadersState = EVaRestInspectorHeadersState::Evicted;
			bChanged = true;
		}
	}
	if (bChanged)
		Touch(Row);
	return bChanged;
}
bool FStore::TryAdmitInternalMarker(const FVaRestInspectorMarkerInfo& Info, uint64 ScopeId, uint64 ClientId,
	bool bContextKnown, bool bMetadataOmitted, const FAdmissionAnchors& Anchors)
{
	const auto Omit = [this] {
		Increment(State.OmittedMarkers);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		Increment(RevisionValue);
		return false;
	};
	if (!Storage || !Budget || bEnumerating || NextMarkerOrdinal == MAX_uint64 || !FMath::IsFinite(Info.ObservedAt) ||
		(Info.Kind != EVaRestInspectorMarkerKind::CaptureOverflow && Info.Kind != EVaRestInspectorMarkerKind::DerivedQueueExpired) ||
		Info.QueueId.Len() < 0 || Info.QueueId.Len() > FNormalizedLimits::MaxStringChars ||
		(!Info.QueueId.IsEmpty() && !Info.QueueId.GetData()) || !ValidateBorrowedSource(Info.QueueId, Anchors))
		return Omit();
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const auto RowBound = Allocator.Bound(sizeof(FRow), alignof(FRow));
	const auto TextBound = Info.QueueId.IsEmpty() ? TOptional<SIZE_T>(0) :
		Allocator.Bound(SIZE_T(Info.QueueId.Len() + 1) * sizeof(TCHAR), alignof(TCHAR));
	int64 Needed = 4096;
	if (!RowBound.IsSet() || !TextBound.IsSet() || !AddChecked(Needed, int64(RowBound.GetValue()), MAX_int64) ||
		!AddChecked(Needed, int64(TextBound.GetValue()), MAX_int64) || !MakeAdmissionRoom({1, Needed, Anchors}))
		return Omit();
	// Keep the accepted Note and its text anchored through BOTH admissions.
	// The complete charge was admitted while all source owners were live.
	FTicketedText QueueId;
	if (!CopyTextAdmitted(Info.QueueId, QueueId))
		return Omit();
	const ERowKeyKind Kind = Info.Kind == EVaRestInspectorMarkerKind::CaptureOverflow ?
		ERowKeyKind::CaptureOverflow : ERowKeyKind::DerivedQueueExpired;
	FRow* Row = AdmitRow({Kind, NextMarkerOrdinal + 1}, false, Anchors);
	if (!Row)
		return Omit();
	Row->MarkerQueueId = MoveTemp(QueueId);
	Row->Value.MarkerInfo = Info;
	Row->Value.MarkerInfo.QueueId = Row->MarkerQueueId.View();
	Row->Value.ScopeId = ScopeId;
	Row->Value.ClientId = ClientId;
	Row->Value.bContextKnown = bContextKnown;
	Row->Value.bMetadataOmitted = bMetadataOmitted;
	Row->Value.bSealed = true;
	++NextMarkerOrdinal;
	Touch(*Row);
	return true;
}
bool FStore::TryAdmitQueueExpiredMarker(FRow& SourceRow, uint64 NoteSerial)
{
	if (!NoteSerial)
		return false;
	for (int32 Index = 0; Index < SourceRow.NumNotes; ++Index)
	{
		const auto& Entry = SourceRow.Notes[(SourceRow.NoteHead + Index) % FNormalizedLimits::NoteSlots];
		if (Entry.Serial != NoteSerial || !Entry.Owner)
			continue;
		const FPacket& Note = Entry.Owner->Get();
		const auto& Fixed = Note.Fixed();
		if (Fixed.Header.Kind != EVaRestTraceKind::Note || Fixed.Scalars.NoteKind != EVaRestTraceNoteKind::QueueExpired ||
			Fixed.Scalars.RequestId != SourceRow.Value.RequestId)
			return false;
		FVaRestInspectorMarkerInfo Info;
		Info.Kind = EVaRestInspectorMarkerKind::DerivedQueueExpired;
		Info.bHasSourceObservation = true;
		Info.SourceSeq = Fixed.Header.Seq;
		Info.SourceTime = Fixed.Header.Time;
		Info.CauseRequestId = Fixed.Scalars.RequestId;
		Info.ObservedAt = ReceiptNow();
		Info.QueueId = Note.Text(EText::QueueId);
		return TryAdmitInternalMarker(Info, SourceRow.Value.ScopeId, SourceRow.Value.ClientId,
			SourceRow.Value.bContextKnown, Fixed.Header.bMetadataOmitted, {SourceRow.IndexSlot, SourceRow.IndexSlot});
	}
	return false;
}
bool FStore::ApplyMarker(FPacket& Packet)
{
	if (NextMarkerOrdinal == MAX_uint64 || Packet.Fixed().Header.Kind != EVaRestTraceKind::Marker)
	{
		Increment(State.OmittedMarkers);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return false;
	}
	const FRowKey Key(ERowKeyKind::CoreMarker, NextMarkerOrdinal + 1);
	FRow* Row = AdmitRow(Key, false);
	if (!Row)
	{
		Increment(State.OmittedMarkers);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return false;
	}
	FStorePacketPtr Owner;
	if (!TakePacket(*Row, Packet, Owner))
	{
		RemoveEligibleRowNow(Row->IndexSlot);
		Increment(State.OmittedMarkers);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return false;
	}
	const FPacketFixed& Fixed = Owner->Get().Fixed();
	Row->Value.ScopeId = Fixed.Scalars.ScopeId;
	Row->Value.ClientId = Fixed.Scalars.ClientId;
	Row->Value.bContextKnown = true;
	Row->Value.bMetadataOmitted = Fixed.Header.bMetadataOmitted;
	Row->Value.MarkerInfo.Kind = EVaRestInspectorMarkerKind::Core;
	Row->Value.MarkerInfo.bHasSourceObservation = true;
	Row->Value.MarkerInfo.SourceSeq = Fixed.Header.Seq;
	Row->Value.MarkerInfo.SourceTime = Fixed.Header.Time;
	Row->Value.MarkerInfo.CauseRequestId = Fixed.Scalars.CauseRequestId;
	Row->Marker = MoveTemp(Owner);
	Row->Value.bSealed = true;
	++NextMarkerOrdinal;
	Touch(*Row);
	return true;
}
bool FStore::Apply(FPacket&& Incoming)
{
	check(IsInGameThread());
	FPacket Packet = MoveTemp(Incoming);
	if (!Storage || bEnumerating || !Packet.IsValid())
		return false;
	const FPacketFixed& Fixed = Packet.Fixed();
	if (Fixed.Header.Generation != Generation)
		return false;
	if (Fixed.Header.Kind != EVaRestTraceKind::Excerpt && !Fixed.Header.bSnapshot)
		LastConsumedMetadataOrdinal = FMath::Max(LastConsumedMetadataOrdinal, Fixed.Header.MetadataOrdinal);
	RefreshLossWitness();
	if (Fixed.Header.Source == EVaRestTraceSource::Socket) return ApplySocketPacket(Packet);
	if (IsKeyCleared(FRowKey(Fixed.Scalars.RequestId))) return false;
	if (IsClearedScope(Fixed.Scalars.ScopeId) && Fixed.Header.Kind != EVaRestTraceKind::Scope) return false;
	if (Fixed.Header.Kind == EVaRestTraceKind::Marker)
		return ApplyMarker(Packet);
	if (Fixed.Header.Kind == EVaRestTraceKind::Client)
	{
		ApplyClient(Fixed.Scalars.ClientId, Fixed.Scalars.ScopeId, Fixed.Scalars.bCreated, Packet.Text(EText::ClientLabel));
		Increment(RevisionValue);
		return true;
	}
	if (Fixed.Header.Kind == EVaRestTraceKind::Scope)
	{
		ApplyScope(Fixed.Scalars.ScopeId, Fixed.Scalars.bOpened, Packet.Text(EText::ScopeLabel), Fixed.Header.bMetadataOmitted, Fixed.Scalars.PIEInstance, Fixed.Scalars.bEditorScope);
		return true;
	}
	const bool bStarted = Fixed.Header.Kind == EVaRestTraceKind::Started;
	const bool bCompleted = Fixed.Header.Kind == EVaRestTraceKind::Completed;
	const bool bExcerpt = Fixed.Header.Kind == EVaRestTraceKind::Excerpt;
	const bool bOrphanKind = Fixed.Header.Kind == EVaRestTraceKind::AttemptDispatched || Fixed.Header.Kind == EVaRestTraceKind::AttemptEnded ||
							 Fixed.Header.Kind == EVaRestTraceKind::Note || bExcerpt;
	if ((!bStarted && !bCompleted && !bOrphanKind) || Fixed.Scalars.RequestId == 0)
		return false;
	if (((Fixed.Header.Kind == EVaRestTraceKind::AttemptDispatched || Fixed.Header.Kind == EVaRestTraceKind::AttemptEnded) && Fixed.Scalars.DispatchId == 0) ||
		(bExcerpt && ((Fixed.Scalars.Owner == EVaRestTraceExcerptOwner::Response && Fixed.Scalars.DispatchId == 0) ||
			 (Fixed.Scalars.Owner == EVaRestTraceExcerptOwner::Request && Fixed.Scalars.DispatchId != 0) ||
			 (Fixed.Scalars.Owner != EVaRestTraceExcerptOwner::Request && Fixed.Scalars.Owner != EVaRestTraceExcerptOwner::Response))))
	{
		Increment(State.ContractViolations);
		return false;
	}
	if (bExcerpt && IsIdRetained(Fixed.Scalars.RequestId))
		return false;
	FRow* Row = Find(Fixed.Scalars.RequestId);
	if (Row && !bExcerpt && (Row->Value.bTerminalKnown || Row->Value.bSealed))
	{
		Increment(State.ContractViolations);
		return false;
	}
	const bool bNew = !Row;
	if (!Row)
		Row = AdmitRow(Fixed.Scalars.RequestId, !bStarted || Fixed.Header.bSnapshot);
	if (!Row)
		return false;
	if (bExcerpt)
	{
		EVaRestInspectorDetailState Detail = EVaRestInspectorDetailState::Absent;
		const EExcerptApplication Result = ApplyExcerpt(*Row, Packet, Detail);
		if (Result == EExcerptApplication::Ignored)
			return false;
		Row->Value.bMetadataOmitted |= Fixed.Header.bMetadataOmitted;
		if (!Row->Value.bTerminalKnown && (bNew || !Row->Value.bPinned))
		{
			Row->Value.bPartial = true;
			Row->Value.EndState = EVaRestInspectorEndState::CaptureInterrupted;
			Increment(OrphanEpoch);
		}
		ObserveStatsFlags(*Row);
		FVaRestInspectorTimelineEntry Timeline;
		Timeline.Kind = Fixed.Header.Kind;
		Timeline.Seq = Fixed.Header.Seq;
		Timeline.Time = Fixed.Header.Time;
		Timeline.Attempt = Fixed.Scalars.Attempt;
		Timeline.DispatchId = Fixed.Scalars.DispatchId;
		Timeline.DetailState = Fixed.Header.bMetadataOmitted ? EVaRestInspectorDetailState::MetadataOmitted : Detail;
		AppendTimeline(*Row, Timeline);
		CompleteMutation(*Row);
		return Result == EExcerptApplication::Resolved;
	}
	// Queue-origin omission is already counted upstream. Preserve its row
	// truth without adding a second Store omission diagnostic.
	Row->Value.bMetadataOmitted |= Fixed.Header.bMetadataOmitted;
	// Snapshot identity and source timestamps before any packet can move into
	// an immutable owner. Receipt/application order is the ring order only.
	FVaRestInspectorTimelineEntry Timeline;
	Timeline.Kind = Fixed.Header.Kind;
	Timeline.Seq = Fixed.Header.Seq;
	Timeline.Time = Fixed.Header.Time;
	Timeline.Attempt = Fixed.Scalars.Attempt;
	Timeline.DispatchId = Fixed.Scalars.DispatchId;
	const FPacketScalars SourceScalars = Fixed.Scalars;
	const FPacketHeader SourceHeader = Fixed.Header;
	const bool bSourceMetadataOmitted = Fixed.Header.bMetadataOmitted;
	TCHAR StatsScratch[FNormalizedLimits::MaxStringChars + 1];
	FStatsKeyView StatsKey;
	bool bStatsKey = false;
	if (bStarted)
	{
		FStatsKeyParts Parts;
		Parts.ScopeId = SourceScalars.ScopeId;
		Parts.ClientId = SourceScalars.ClientId;
		Parts.Endpoint = SourceScalars.Endpoint;
		Parts.bContextKnown = true;
		Parts.Verb = Packet.Text(EText::Verb);
		Parts.PathTemplate = Packet.Text(EText::PathTemplate);
		Parts.Url = Packet.Text(EText::Url);
		bStatsKey = BuildStatsKey(Parts, MakeArrayView(StatsScratch), StatsKey);
	}
	const bool bReplay = SourceScalars.OriginalRequestId != 0 || !Packet.Text(EText::QueueId).IsEmpty();
	bool bDuplicateNote = false;
	if (Fixed.Header.Kind == EVaRestTraceKind::Note && Row->Notes.IsAllocated())
		for (int32 Index = 0; Index < Row->NumNotes; ++Index)
		{
			const auto& Existing = Row->Notes[(Row->NoteHead + Index) % FNormalizedLimits::NoteSlots];
			if (Existing.Owner && Existing.Owner->Get().Fixed().Header.Seq == Fixed.Header.Seq &&
				Existing.Owner->Get().Fixed().Scalars.NoteKind == SourceScalars.NoteKind)
				bDuplicateNote = true;
		}
	FLinkSeed ObservedLink;
	const bool bHasObservedLink = InferObservedLink(Fixed.Header.Kind, SourceScalars, Packet.Text(EText::QueueId), ObservedLink);
	uint64 NoteSerial = 0;
	if (bStarted)
	{
		SetStartedScalars(*Row, Fixed.Scalars);
		Row->Value.bPinned = true;
		Row->Value.EndState = EVaRestInspectorEndState::InFlight;
		Row->Evidence = Fixed.Header.bSnapshot ? ELivenessEvidence::Snapshot : ELivenessEvidence::Started;
		if (bNew && !Fixed.Header.bSnapshot && !EnumHasAnyFlags(Fixed.Scalars.Flags, EVaRestTraceRequestFlags::Partial) &&
			LossWitness && bLossWitnessBound && !bLossDirty && LossWitness->LossEpoch.load(std::memory_order_acquire) == GenerationLossEpoch)
		{
			Row->Value.DispatchHistory = EVaRestInspectorDispatchHistory::KnownNeverDispatched;
		}
		ObserveStatsStarted(*Row, Fixed, bStatsKey ? &StatsKey : nullptr, Fixed.Header.bSnapshot, bReplay);
		if (!Row->Started)
		{
			FStorePacketPtr Owner;
			if (TakePacket(*Row, Packet, Owner))
				AdoptAttachedPacket(Row->Value.RequestId, MoveTemp(Owner));
			else
			{
				Row->Value.bMetadataOmitted = true;
				AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
			}
		}
		Timeline.DetailState = Row->Started && !Row->Started->Get().Fixed().Header.bMetadataOmitted ?
			EVaRestInspectorDetailState::Present : EVaRestInspectorDetailState::MetadataOmitted;
	}
	else if (bCompleted)
	{
		ObserveStatsCompletion(*Row, Fixed);
		ApplyCompletion(*Row, Packet);
		Timeline.DetailState = Row->Value.CompletedMetadataState;
		if (HasPendingExcerpt(*Row))
			AddDeadline(*Row);
	}
	else if (bNew || !Row->Value.bPinned)
	{
		Row->Value.bPartial = true;
		Row->Value.EndState = EVaRestInspectorEndState::CaptureInterrupted;
		Increment(OrphanEpoch);
	}
	if (!bStarted && !bCompleted)
	{
		if (Timeline.Kind == EVaRestTraceKind::AttemptDispatched || Timeline.Kind == EVaRestTraceKind::AttemptEnded)
		{
			// This independently deduped scalar observation precedes optional
			// detail ownership. ApplyPhysical's void return is not evidence.
			ObserveStatsPhysical(*Row, SourceHeader, SourceScalars);
			ApplyPhysical(*Row, Packet);
			const FDispatchSlot* Slot = FindDispatch(*Row, SourceScalars);
			const bool bAvailable = Slot && (Timeline.Kind == EVaRestTraceKind::AttemptDispatched ?
				!Slot->DispatchedFixed.Header.bMetadataOmitted && Slot->HeadersState != EVaRestInspectorHeadersState::MetadataOmitted :
				!Slot->EndedFixed.Header.bMetadataOmitted);
			Timeline.DetailState = bAvailable ? EVaRestInspectorDetailState::Present : EVaRestInspectorDetailState::MetadataOmitted;
		}
		else if (Timeline.Kind == EVaRestTraceKind::Note)
		{
			Timeline.DetailState = ApplyNote(*Row, Packet, NoteSerial);
			if (NoteSerial != 0)
				ObserveStatsNote(*Row, SourceScalars, bDuplicateNote);
		}
	}
	ObserveStatsFlags(*Row);
	if (bSourceMetadataOmitted)
		Timeline.DetailState = EVaRestInspectorDetailState::MetadataOmitted;
	AppendTimeline(*Row, Timeline, NoteSerial);
	CompleteMutation(*Row);
	if (bHasObservedLink)
		TryAdmitLink(ObservedLink, {Row->IndexSlot, Packet.IsValid() ? INDEX_NONE : Row->IndexSlot});
	if (NoteSerial != 0 && SourceScalars.NoteKind == EVaRestTraceNoteKind::QueueExpired)
		TryAdmitQueueExpiredMarker(*Row, NoteSerial);
	return true;
}
bool FStore::IsIdRetained(uint64 Id) const { return IsKeyRetained(FRowKey(Id)); }
bool FStore::IsKeyRetained(const FRowKey& Key) const
{
 if (!Storage || !Key.Id || Storage->RetainedLookupCapacity<=0) return false;
 const uint32 Mask=uint32(Storage->RetainedLookupCapacity-1),Start=HashRowKey(Key);
 for (uint32 Offset=0;Offset<=Mask;++Offset)
 {
  const auto& Entry=Storage->RetainedLookup[int32((Start+Offset)&Mask)];
  if (Entry.State==FStorage::EIndexState::Empty) return false;
  if (Entry.State==FStorage::EIndexState::Occupied && Entry.RequestId==Key.Id && Entry.Kind==Key.Kind)
   return Entry.RingSlot>=0 && Entry.RingSlot<Storage->RetainedCapacity && Storage->RetainedIds[Entry.RingSlot].RequestId==Key.Id && Storage->RetainedIds[Entry.RingSlot].Kind==Key.Kind;
 }
 return false;
}
bool FStore::IsKeyCleared(const FRowKey& Key) const
{
 if (!Storage || !Key.Id || Storage->RetainedLookupCapacity<=0) return false;
 const uint32 Mask=uint32(Storage->RetainedLookupCapacity-1),Start=HashRowKey(Key);
 for (uint32 Offset=0;Offset<=Mask;++Offset)
 {
  const auto& Entry=Storage->RetainedLookup[int32((Start+Offset)&Mask)];
  if (Entry.State==FStorage::EIndexState::Empty) return false;
  if (Entry.State==FStorage::EIndexState::Occupied && Entry.RequestId==Key.Id && Entry.Kind==Key.Kind && Entry.RingSlot>=0 && Entry.RingSlot<Storage->RetainedCapacity)
   return Storage->RetainedIds[Entry.RingSlot].Cleared;
 }
 return false;
}
// Ring eviction is steady-state work on a busy socket. Leaving deleted slots
// eventually removes every empty bucket and turns misses into full-table scans.
// Shift entries whose circular probe path crosses the hole, fixing back-links.
void FStore::EraseRetainedLookup(int32 Index)
{
	const uint32 Mask = uint32(Storage->RetainedLookupCapacity - 1);
	uint32 Hole = uint32(Index);
	for (uint32 Scan = (Hole + 1) & Mask; ; Scan = (Scan + 1) & Mask)
	{
		const auto& Entry = Storage->RetainedLookup[int32(Scan)];
		if (Entry.State == FStorage::EIndexState::Empty)
			break;
		check(Entry.State == FStorage::EIndexState::Occupied);
		const uint32 Home = HashRowKey(FRowKey(Entry.Kind, Entry.RequestId)) & Mask;
		if (((Hole - Home) & Mask) < ((Scan - Home) & Mask))
		{
			Storage->RetainedLookup[int32(Hole)] = Entry;
			Storage->RetainedIds[Entry.RingSlot].LookupSlot = int32(Hole);
			Hole = Scan;
		}
	}
	Storage->RetainedLookup[int32(Hole)] = {};
}
void FStore::ForgetRetainedKey(const FRowKey& Key)
{
 if (!Storage || !Key.Id || Storage->RetainedLookupCapacity<=0) return;
 const uint32 Mask=uint32(Storage->RetainedLookupCapacity-1),Start=HashRowKey(Key);
 for (uint32 Offset=0;Offset<=Mask;++Offset)
 {
  auto& Entry=Storage->RetainedLookup[int32((Start+Offset)&Mask)]; if (Entry.State==FStorage::EIndexState::Empty) return;
  if (Entry.State==FStorage::EIndexState::Occupied && Entry.RequestId==Key.Id && Entry.Kind==Key.Kind)
  {
   if (Entry.RingSlot>=0 && Entry.RingSlot<Storage->RetainedCapacity) Storage->RetainedIds[Entry.RingSlot]={};
   EraseRetainedLookup(int32((Start+Offset)&Mask)); return;
  }
 }
}
const FStatsCaptureState* FStore::RetainedStats(uint64 RequestId) const
{
	if (!Storage || RequestId == 0 || Storage->RetainedLookupCapacity <= 0)
		return nullptr;
	const uint32 Mask = uint32(Storage->RetainedLookupCapacity - 1);
	const uint32 Start = HashRequestId(RequestId);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const auto& Entry = Storage->RetainedLookup[int32((Start + Offset) & Mask)];
		if (Entry.State == EStoreIndexState::Empty) return nullptr;
		if (Entry.State == EStoreIndexState::Occupied && Entry.RequestId == RequestId && Entry.Kind == ERowKeyKind::Http && Entry.RingSlot >= 0 && Entry.RingSlot < Storage->RetainedCapacity)
		{
			const auto& Retained = Storage->RetainedIds[Entry.RingSlot];
			return Retained.RequestId == RequestId && Retained.Kind == ERowKeyKind::Http && !Retained.Cleared ? &Retained.Stats : nullptr;
		}
	}
	return nullptr;
}
void FStore::RetainKey(const FRowKey& Key,const FStatsCaptureState* Stats,bool Cleared,uint64 Scope,bool ContextKnown)
{
	const uint64 RequestId = Key.Id;
	check(Storage && RequestId && Storage->RetainedCapacity > 0 && Storage->RetainedLookupCapacity > 0);
	if (IsKeyRetained(Key))
	{
		const uint32 Mask = uint32(Storage->RetainedLookupCapacity - 1);
		const uint32 Start = HashRowKey(Key);
		for (uint32 Offset = 0; Offset <= Mask; ++Offset)
		{
			const auto& Existing = Storage->RetainedLookup[int32((Start + Offset) & Mask)];
			if (Existing.State == EStoreIndexState::Occupied && Existing.RequestId == RequestId && Existing.Kind == Key.Kind)
			{
				auto& Retained = Storage->RetainedIds[Existing.RingSlot];
				Retained.Stats = Stats && !Cleared ? *Stats : FStatsCaptureState{}; Retained.Cleared |= Cleared; Retained.ScopeId = Scope; Retained.ContextKnown = ContextKnown;
				return;
			}
		}
		checkNoEntry();
	}
	int32 RingSlot = INDEX_NONE;
	if (Storage->NumRetained == Storage->RetainedCapacity)
	{
		RingSlot = Storage->RetainedHead;
		auto& Retained = Storage->RetainedIds[RingSlot];
		if (Retained.RequestId)
		{
			const int32 OldLookup = Retained.LookupSlot;
			check(OldLookup >= 0 && OldLookup < Storage->RetainedLookupCapacity);
			auto& OldEntry = Storage->RetainedLookup[OldLookup];
			check(OldEntry.State == FStorage::EIndexState::Occupied && OldEntry.RequestId == Retained.RequestId && OldEntry.Kind == Retained.Kind && OldEntry.RingSlot == RingSlot);
			EraseRetainedLookup(OldLookup);
		}
		Storage->RetainedHead = (Storage->RetainedHead + 1) % Storage->RetainedCapacity;
	}
	else
	{
		RingSlot = (Storage->RetainedHead + Storage->NumRetained) % Storage->RetainedCapacity;
		++Storage->NumRetained;
	}
	const uint32 Mask = uint32(Storage->RetainedLookupCapacity - 1);
	const uint32 Start = HashRowKey(Key);
	int32 LookupSlot = INDEX_NONE;
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Candidate = int32((Start + Offset) & Mask);
		if (Storage->RetainedLookup[Candidate].State == FStorage::EIndexState::Empty)
		{
			LookupSlot = Candidate;
			break;
		}
	}
	check(LookupSlot != INDEX_NONE);
	auto& Lookup = Storage->RetainedLookup[LookupSlot];
	Lookup.State = FStorage::EIndexState::Occupied;
	Lookup.RequestId = RequestId;
	Lookup.Kind = Key.Kind;
	Lookup.RingSlot = RingSlot;
	Storage->RetainedIds[RingSlot].RequestId = RequestId;
	Storage->RetainedIds[RingSlot].LookupSlot = LookupSlot;
	auto& Retained = Storage->RetainedIds[RingSlot]; Retained.Kind = Key.Kind; Retained.ScopeId = Scope; Retained.ContextKnown = ContextKnown; Retained.Cleared = Cleared;
	Retained.Stats = Stats && !Cleared ? *Stats : FStatsCaptureState{};
}
void FStore::RetainRemovedId(const FRow& Row,bool Cleared)
{ RetainKey(Row.Key,Row.Key.Kind==ERowKeyKind::Http ? &Row.Stats : nullptr,Cleared,Row.Value.ScopeId,Row.Value.bContextKnown); }
void FStore::ResetRetainedIds()
{
	if (!Storage)
		return;
	for (int32 Index = 0; Index < Storage->RetainedCapacity; ++Index)
		Storage->RetainedIds[Index] = {};
	for (int32 Index = 0; Index < Storage->RetainedLookupCapacity; ++Index)
		Storage->RetainedLookup[Index] = {};
	Storage->RetainedHead = 0;
	Storage->NumRetained = 0;
}
bool FStore::RemoveEligibleRow(uint64 RequestId)
{
	check(IsInGameThread());
	if (!Storage || !RequestId)
		return false;
	const uint32 Mask = uint32(Storage->IndexCapacity - 1);
	const uint32 Start = HashRequestId(RequestId);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Slot = int32((Start + Offset) & Mask);
		auto& Entry = Storage->Index[Slot];
		if (Entry.State == FStorage::EIndexState::Empty)
			return false;
		if (Entry.State != FStorage::EIndexState::Occupied || Entry.Key.Kind != ERowKeyKind::Http || Entry.Key.Id != RequestId)
			continue;
		if (!Entry.Row || !CanReleaseWhole(*Entry.Row))
			return false;
		if (bEnumerating)
		{
			Entry.bRemovePending = true;
			return true;
		}
		return RemoveEligibleRowNow(Slot);
	}
	return false;
}
bool FStore::RemoveEligibleRowNow(int32 IndexSlot, bool RetainId, bool Cleared)
{
	check(Storage && IndexSlot >= 0 && IndexSlot < Storage->IndexCapacity && !bEnumerating);
	auto& Entry = Storage->Index[IndexSlot];
	if (Entry.State != FStorage::EIndexState::Occupied || !Entry.Row || !CanReleaseWhole(*Entry.Row))
		return false;
	FRow& Row = *Entry.Row;
	if (Row.Key.Kind == ERowKeyKind::Http)
		CloseStats(Row, EStatsClosure::Removed);
	RemoveDeadline(Row);
	UnlinkArrival(Row);
	if (Row.Key.Kind == ERowKeyKind::Socket) while (Row.SocketFrames.Num()) DropSocketFrame(Row);
	if (RetainId && (Row.Key.Kind == ERowKeyKind::Http || Row.Key.Kind == ERowKeyKind::Socket) && Row.Key.Id != 0)
		RetainRemovedId(Row, Cleared);
	Entry.bRemovePending = false;
	Entry.Row.Reset();
	Entry.Key = FRowKey();
	Entry.State = FStorage::EIndexState::Deleted;
	Increment(RevisionValue);
	return true;
}
bool FStore::BindLossWitness(TSharedRef<FPendingAccount, ESPMode::ThreadSafe> Pending)
{
	check(IsInGameThread());
	if (!Storage || !Budget || bEnumerating || !Pending->Lifetime || Pending->Lifetime != Budget->Lifetime)
		return false;
	if (LossWitness && LossWitness.Get() != &Pending.Get())
		return false;
	const auto OriginalPending = OriginatingPending.Pin();
	if (OriginalPending && OriginalPending.Get() != &Pending.Get())
		return false;
	if (!OriginalPending && bOriginatingPendingBound)
		return false;
	if (LossWitness.Get() == &Pending.Get() && bLossWitnessBound)
		return true;
	InvalidateKnownNeverHistory();
	LossWitness = Pending;
	OriginatingPending = Pending;
	bOriginatingPendingBound = true;
	GenerationLossEpoch = 0;
	bLossWitnessBound = false;
	bLossDirty = true;
	ResetLossObservation();
	return true;
}
void FStore::ResetLossObservation()
{
	if (!Storage)
		return;
	Storage->ObservedLoss = {};
	Storage->bLossEpisode = false;
	if (LossWitness)
	{
		Storage->ObservedLoss.Dropped = LossWitness->DroppedCount.load(std::memory_order_acquire);
		Storage->ObservedLoss.Bytes = LossWitness->DroppedBytes.load(std::memory_order_acquire);
		Storage->ObservedLoss.Metadata = LossWitness->MetadataOmitted.load(std::memory_order_acquire);
		Storage->ObservedLoss.Excerpts = LossWitness->ExcerptsSkipped.load(std::memory_order_acquire);
	}
}
void FStore::ObserveQueueLoss(uint64 InGeneration, const FPendingAccount& Source)
{
	check(IsInGameThread());
	if (!Storage || !Budget || bEnumerating || InGeneration != Generation || LossWitness.Get() != &Source ||
		!Source.Lifetime || Source.Lifetime != Budget->Lifetime)
		return;
	RefreshLossWitness();
	const FStorage::FQueueLossTotals Current{
		Source.DroppedCount.load(std::memory_order_acquire), Source.DroppedBytes.load(std::memory_order_acquire),
		Source.MetadataOmitted.load(std::memory_order_acquire), Source.ExcerptsSkipped.load(std::memory_order_acquire)};
	const auto Previous = Storage->ObservedLoss;
	Storage->ObservedLoss = Current;
	const bool bWasSaturated = State.bLossCountersSaturated;
	State.bLossCountersSaturated |= Current.Dropped == MAX_uint64 || Current.Bytes == MAX_uint64 ||
		Current.Metadata == MAX_uint64 || Current.Excerpts == MAX_uint64;
	if (Current.Dropped < Previous.Dropped || Current.Bytes < Previous.Bytes ||
		Current.Metadata < Previous.Metadata || Current.Excerpts < Previous.Excerpts)
	{
		Increment(State.ContractViolations);
		Storage->bLossEpisode = false;
		Increment(RevisionValue);
		return;
	}
	FVaRestInspectorMarkerInfo Info;
	Info.Kind = EVaRestInspectorMarkerKind::CaptureOverflow;
	Info.DroppedEvents = Current.Dropped - Previous.Dropped;
	Info.DroppedBytes = Current.Bytes - Previous.Bytes;
	Info.MetadataOmitted = Current.Metadata - Previous.Metadata;
	Info.ExcerptsSkipped = Current.Excerpts - Previous.Excerpts;
	Info.bLossSaturated = State.bLossCountersSaturated;
	if (FStatsGroup* Overflow = FindOrAdmitOverflowStatsGroup())
	{
		AddObservation(Overflow->Dropped, Info.DroppedEvents, Overflow->bSaturated);
		Overflow->bSaturated |= State.bLossCountersSaturated;
	}
	const bool bNewLoss = Info.DroppedEvents || Info.DroppedBytes || Info.MetadataOmitted || Info.ExcerptsSkipped;
	if (!bNewLoss)
	{
		Storage->bLossEpisode = false;
		if (bWasSaturated != State.bLossCountersSaturated)
			Increment(RevisionValue);
		return;
	}
	AddObservation(State.DroppedEvents, Info.DroppedEvents, State.bLossCountersSaturated);
	AddObservation(State.DroppedBytes, Info.DroppedBytes, State.bLossCountersSaturated);
	AddObservation(State.MetadataOmitted, Info.MetadataOmitted, State.bLossCountersSaturated);
	AddObservation(State.ExcerptsSkipped, Info.ExcerptsSkipped, State.bLossCountersSaturated);
	Info.bLossSaturated = State.bLossCountersSaturated;
	Increment(RevisionValue);
	const bool bAttempt = !Storage->bLossEpisode;
	Storage->bLossEpisode = true;
	if (bAttempt)
	{
		Info.ObservedAt = ReceiptNow();
		TryAdmitInternalMarker(Info, 0, 0, false, false, {});
	}
}
void FStore::RefreshLossWitness() const
{
	check(IsInGameThread());
	if (bEnumerating)
		return;
	if (!LossWitness)
	{
		bLossWitnessBound = false;
		bLossDirty = true;
		return;
	}
	const uint64 Current = LossWitness->LossEpoch.load(std::memory_order_acquire);
	if (Current == MAX_uint64 || !bLossWitnessBound || Current != GenerationLossEpoch)
	{
		if (!bLossDirty)
			InvalidateKnownNeverHistory();
		bLossDirty = true;
	}
}
void FStore::InvalidateKnownNeverHistory() const
{
	check(IsInGameThread() && !bEnumerating);
	ForEachRow([this](FRow& Row) {
		if (!Row.Value.bSealed && Row.Value.DispatchHistory == EVaRestInspectorDispatchHistory::KnownNeverDispatched)
		{
			Row.Value.DispatchHistory = EVaRestInspectorDispatchHistory::Unknown;
			Touch(Row);
		}
	});
}
void FStore::FlushDeferredRemovals()
{
	if (!Storage)
		return;
	for (int32 Index = 0; Index < Storage->IndexCapacity; ++Index)
	{
		auto& Entry = Storage->Index[Index];
		if (!Entry.bRemovePending)
			continue;
		Entry.bRemovePending = false;
		if (Entry.State == FStorage::EIndexState::Occupied && Entry.Row)
			RemoveEligibleRowNow(Index);
	}
}
void FStore::FlushDeferred()
{
	if (bEnumerating)
		return;
	RefreshLossWitness();
	if (bGenerationPending)
	{
		const uint64 NewGeneration = DeferredGeneration;
		const uint64 ConsumedOrdinal = DeferredConsumedOrdinal;
		bGenerationPending = false;
		BeginGeneration(NewGeneration, ConsumedOrdinal);
	}
	if (bClearPending)
	{
		bClearPending = false;
		bStopPending = false;
		bExpiryPending = false;
		Clear();
		return;
	}
	if (bInterruptPending) { bInterruptPending=false; InterruptOpenRows(); }
	if (bStopPending)
	{
		bStopPending = false;
		StopPendingExcerpts();
	}
	if (bExpiryPending)
	{
		bExpiryPending = false;
		ExpirePendingExcerpts();
	}
	FlushDeferredRemovals();
}
void FStore::BeginGeneration(uint64 InGeneration, uint64 ConsumedOrdinal)
{
	check(IsInGameThread());
	if (bEnumerating)
	{
		DeferredGeneration = InGeneration;
		DeferredConsumedOrdinal = ConsumedOrdinal;
		bGenerationPending = true;
		return;
	}
	InvalidateKnownNeverHistory();
	GenerationLossEpoch = LossWitness ? LossWitness->LossEpoch.load(std::memory_order_acquire) : 0;
	bLossWitnessBound = LossWitness.IsValid();
	bLossDirty = !bLossWitnessBound || GenerationLossEpoch == MAX_uint64;
	Generation = InGeneration;
	LastConsumedMetadataOrdinal = ConsumedOrdinal;
	OrphanEpoch = 0;
	CurrentReconciliationStamp = 0;
	if (!Storage)
		return;
	ResetLossObservation();
	ForEachRow([&](FRow& Row) {
		if (Row.Value.bTerminalKnown || Row.Value.bSealed)
			return;
		Row.Value.BirthMetadataOrdinal = ConsumedOrdinal;
		Row.PresenceStamp = 0;
	});
}
void FStore::Clear()
{
	RecordCumulativeDiagnostics();
	check(IsInGameThread());
	if (bEnumerating)
	{
		bClearPending = true;
		return;
	}
	bStopPending = false;
	bExpiryPending = false;
	if (!Storage)
	{
		if (State.bPendingLimits)
			ReleaseFixedStorage();
		return;
	}
	while (Storage->NumDeadline > 0)
	{
		FRow* Row = Storage->Index[Storage->DeadlineHeap[0].IndexSlot].Row.Get();
		check(Row);
		RemoveDeadline(*Row);
	}
	for (int32 Index = 0; Index < Storage->IndexCapacity; ++Index)
	{
		Storage->Index[Index].bRemovePending = false;
		Storage->Index[Index].Row.Reset();
		Storage->Index[Index].Key = FRowKey();
		Storage->Index[Index].State = FStorage::EIndexState::Empty;
	}
	ResetArrival();
	for (int32 Index = 0; Index < Storage->NumClients; ++Index)
		Storage->Clients[Index].Reset();
	for (int32 Index = 0; Index < Storage->Plan.ClientLookupCapacity; ++Index)
		Storage->ClientLookup[Index] = FClientLookupEntry{};
	Storage->NumClients = 0;
	for (int32 I=0;I<Storage->NumScopes;++I) Storage->Scopes[I]=FScopeEntry{};
	Storage->NumScopes=0;
	ClearStats();
	Storage->SocketStats.Reset(); Storage->NumSocketStats=Storage->SocketStatsCapacity=0;
	ClearLinks();
	Storage->bProcessObserved = Storage->bProcessOpen = false;
	State.DroppedEvents = State.DroppedBytes = State.MetadataOmitted = State.ExcerptsSkipped = 0;
	State.bLossCountersSaturated = false;
	RecordCumulativeDiagnostics();
	ResetLossObservation();
	CurrentReconciliationStamp = 0;
	OrphanEpoch = 0;
	ResetRetainedIds();
	Increment(RevisionValue);
	if (State.bPendingLimits)
		ReleaseFixedStorage();
}
void FStore::RequestLimits(const FNormalizedLimits& Requested)
{
	check(IsInGameThread());
	RequestedLimits = Requested;
	State.RequestedStoreLimit = Requested.StoreBytes;
	State.bPendingLimits = State.bPendingLimits || Requested.StoreBytes != Limits.StoreBytes ||
		Requested.PendingBytes != Limits.PendingBytes || Requested.PendingEvents != Limits.PendingEvents || Requested.MaxRecords != Limits.MaxRecords;
}
void FStore::ReleaseFixedStorage()
{
	RecordCumulativeDiagnostics();
	check(IsInGameThread() && !bEnumerating);
	if (Budget)
	{
		State.StoreBytes = Budget->UsedBytes.load(std::memory_order_acquire);
		State.StorePeakBytes = Budget->PeakBytes.load(std::memory_order_acquire);
		State.SnapshotControllers = int32(Budget->SnapshotControllers.load(std::memory_order_acquire));
	}
	Storage.Reset();
	LossWitness.Reset();
	GenerationLossEpoch = 0;
	bLossWitnessBound = false;
	bLossDirty = true;
	Budget.SafeRelease();
}
bool FStore::CanRecreateAccount(const FBudgetAccount& OldBudget, const FPendingAccount& OldPending) const
{
	check(IsInGameThread());
	const auto OriginalPending = OriginatingPending.Pin();
	return OriginatingAccountIdentity != 0 && OldBudget.Identity == OriginatingAccountIdentity &&
		OriginalPending.Get() == &OldPending &&
		!bEnumerating && !bClearPending && !bGenerationPending && !bStopPending && !bExpiryPending && !Storage && !Budget &&
		OldBudget.ControlLeases.load(std::memory_order_acquire) == 1 && OldBudget.Lifetime && OldPending.Lifetime == OldBudget.Lifetime &&
		OldBudget.UsedBytes.load(std::memory_order_acquire) == OldBudget.BootstrapBytes &&
		OldBudget.SnapshotControllers.load(std::memory_order_acquire) == 0 && OldBudget.Probe.LiveControllers.load(std::memory_order_acquire) == 0 &&
		OldBudget.Lifetime->Probe.LiveBacking.load(std::memory_order_acquire) == 0 &&
		OldPending.Count.load(std::memory_order_acquire) == 0 && OldPending.Bytes.load(std::memory_order_acquire) == 0 &&
		OldPending.ExcerptReservations.load(std::memory_order_acquire) == 0;
}
bool FStore::CompleteRecreation(const FNormalizedLimits& Effective,
	const FBudgetAccount& OldBudget, const FPendingAccount& OldPending,
	TRefCountPtr<FBudgetAccount> NewBudget, TSharedRef<FPendingAccount, ESPMode::ThreadSafe> NewPending)
{
	check(IsInGameThread());
	if (!CanRecreateAccount(OldBudget, OldPending) || !NewBudget || !NewBudget->Lifetime || NewBudget->Lifetime != OldBudget.Lifetime ||
		NewBudget->Identity == 0 || NewBudget->Identity == OldBudget.Identity || &NewPending.Get() == &OldPending ||
		NewPending->Lifetime != OldBudget.Lifetime || Effective.StoreBytes != RequestedLimits.StoreBytes ||
		Effective.PendingBytes != RequestedLimits.PendingBytes || Effective.PendingEvents != RequestedLimits.PendingEvents ||
		Effective.MaxRecords != RequestedLimits.MaxRecords || NewBudget->Limit != Effective.StoreBytes ||
		NewPending->ByteLimit != Effective.PendingBytes || NewPending->CountLimit != Effective.PendingEvents ||
		NewBudget->UsedBytes.load(std::memory_order_acquire) != NewBudget->BootstrapBytes ||
		NewBudget->SnapshotControllers.load(std::memory_order_acquire) != 0 || NewBudget->Probe.LiveControllers.load(std::memory_order_acquire) != 0 ||
		NewPending->Count.load(std::memory_order_acquire) != 0 || NewPending->Bytes.load(std::memory_order_acquire) != 0 ||
		NewPending->ExcerptReservations.load(std::memory_order_acquire) != 0)
	{
		return false;
	}
	NewBudget->InheritLifetime(OldBudget);
	CarryPendingLifetime(OldPending, *NewPending);
	const FNormalizedLimits Previous = Limits;
	Limits = Effective;
	if (!InitializeStorage(NewBudget))
	{
		Limits = Previous;
		State.EffectiveStoreLimit = Previous.StoreBytes;
		State.bPendingLimits = true;
		Storage.Reset();
		Budget.SafeRelease();
		return false;
	}
	OriginatingAccountIdentity = NewBudget->Identity;
	OriginatingPending = NewPending;
	bOriginatingPendingBound = true;
	RequestedLimits = Effective;
	State.EffectiveStoreLimit = Effective.StoreBytes;
	State.RequestedStoreLimit = Effective.StoreBytes;
	State.bPendingLimits = false;
	return true;
}
uint64 FStore::Revision() const
{
	check(IsInGameThread());
	return RevisionValue;
}
FStringView FStore::ClientLabel(uint64 ClientId, TOptional<uint64> ExpectedScope) const
{
	if (!Storage || ClientId == 0)
		return {};
	const uint32 Mask = uint32(Storage->Plan.ClientLookupCapacity - 1);
	const uint32 Start = HashRequestId(ClientId);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const auto& Lookup = Storage->ClientLookup[int32((Start + Offset) & Mask)];
		if (Lookup.State == FStorage::EIndexState::Empty)
			return {};
		if (Lookup.State == FStorage::EIndexState::Occupied && Lookup.ClientId == ClientId)
		{
			const FClientEntry& Client = Storage->Clients[Lookup.ClientSlot];
			if (ExpectedScope.IsSet() && Client.ScopeId != ExpectedScope.GetValue())
				return {};
			return Client.Label ? FStringView(Client.Label, Client.Chars) : FStringView();
		}
	}
	return {};
}
FStringView FStore::RowClientLabel(const FRow& Row) const
{
	return Row.Value.Kind == EVaRestInspectorRecordKind::Http && Row.Value.bContextKnown ?
		ClientLabel(Row.Value.ClientId, Row.Value.ScopeId) : FStringView();
}
bool FStore::CopyTextAdmitted(FStringView Source, FTicketedText& Out)
{
	if (Out.Data || Out.Credit.GetAccount())
		return false;
	if (Source.IsEmpty())
		return true;
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const SIZE_T Request = (SIZE_T(Source.Len()) + 1) * sizeof(TCHAR);
	const auto Bound = Allocator.Bound(Request, alignof(TCHAR));
	if (!Bound.IsSet())
		return false;
	auto Credit = FStoreCredit::Acquire(Budget, int64(Bound.GetValue()));
	if (!Credit.IsSet())
		return false;
	void* Memory = Allocator.AllocateReserved(Request, alignof(TCHAR), Bound.GetValue());
	if (!Memory)
		return false;
	FMemory::Memcpy(Memory, Source.GetData(), SIZE_T(Source.Len()) * sizeof(TCHAR));
	static_cast<TCHAR*>(Memory)[Source.Len()] = TCHAR(0);
	Allocator.Counters().TextBytesCopied.fetch_add(int64(Request));
	Out.Credit = MoveTemp(Credit.GetValue());
	Out.Data = static_cast<const TCHAR*>(Memory);
	Out.Chars = Source.Len();
	return true;
}
bool FStore::AdmitText(FStringView Source, const FAdmissionAnchors& Anchors, FTicketedText& Out)
{
	if (Out.Data || Out.Credit.GetAccount() || Source.Len() < 0 || Source.Len() > FNormalizedLimits::MaxStringChars ||
		(Source.Len() > 0 && !Source.GetData()) || !ValidateBorrowedSource(Source, Anchors))
	{
		return false;
	}
	if (Source.IsEmpty())
		return true;
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const SIZE_T Request = (SIZE_T(Source.Len()) + 1) * sizeof(TCHAR);
	const auto Bound = Allocator.Bound(Request, alignof(TCHAR));
	return Bound.IsSet() && MakeAdmissionRoom({0, int64(Bound.GetValue()), Anchors}) && CopyTextAdmitted(Source, Out);
}
bool FStore::ValidateBorrowedSource(FStringView Source, const FAdmissionAnchors& Anchors) const
{
	if (Source.IsEmpty() || Anchors.BorrowedSourceIndexSlot == INDEX_NONE)
		return true;
	if (!Storage || Anchors.BorrowedSourceIndexSlot < 0 || Anchors.BorrowedSourceIndexSlot >= Storage->IndexCapacity)
		return false;
	const auto& Entry = Storage->Index[Anchors.BorrowedSourceIndexSlot];
	if (Entry.State != FStorage::EIndexState::Occupied || !Entry.Row)
		return false;
	const auto Contains = [&Source](const FVaRestInspectorPacketView& View) {
		if (!View.Fixed || Source.IsEmpty())
			return false;
		const uint8* Begin = View.Backing.GetData();
		const uint8* End = Begin + View.Backing.Num();
		const uint8* TextBegin = reinterpret_cast<const uint8*>(Source.GetData());
		const uint8* TextEnd = TextBegin + SIZE_T(Source.Len()) * sizeof(TCHAR);
		return TextBegin >= Begin && TextEnd <= End;
	};
	const auto& Row = *Entry.Row;
	if ((Row.Started && Contains(Row.Started->View())) || (Row.Completed && Contains(Row.Completed->View())) ||
		(Row.Marker && Contains(Row.Marker->View())) || (Row.RequestExcerpt && Contains(Row.RequestExcerpt->View())))
		return true;
	if (Row.Notes.IsAllocated())
		for (int32 Index = 0; Index < FNormalizedLimits::NoteSlots; ++Index)
			if (Row.Notes[Index].Owner && Contains(Row.Notes[Index].Owner->View()))
				return true;
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
	{
		const auto& Slot = *Row.Dispatches[Index];
		if ((Slot.Ended && Contains(Slot.Ended->View())) || (Slot.ResponseExcerpt && Contains(Slot.ResponseExcerpt->View())) ||
			(Slot.Headers && Contains(Slot.Headers->View())))
			return true;
	}
	return false;
}
const FStatsGroup* FStore::FindStatsGroup(const FStatsKeyView& Key) const
{
	if (!Storage || Storage->Plan.StatsIndexCapacity <= 0 || Key.Key.Len() < 0 || Key.Key.Len() > FNormalizedLimits::MaxStringChars)
		return nullptr;
	const uint32 Mask = uint32(Storage->Plan.StatsIndexCapacity - 1);
	const uint32 Start = HashStatsKey(Key);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const auto& Entry = Storage->StatsIndex[int32((Start + Offset) & Mask)];
		if (Entry.State == FStorage::EIndexState::Empty)
			return nullptr;
		const FStatsGroupSlot* Slot = Entry.Slot();
		if (Entry.State == FStorage::EIndexState::Occupied && Slot && Slot->Value.ScopeId == Key.ScopeId &&
			Slot->Value.ClientId == Key.ClientId && Slot->Value.Endpoint == Key.Endpoint && Slot->Key.View() == Key.Key)
		{
			return &Slot->Value;
		}
	}
	return nullptr;
}
FStatsGroup* FStore::FindOrAdmitOverflowStatsGroup()
{
	return Storage && Storage->OverflowStats ? &Storage->OverflowStats->Value : nullptr;
}
FStatsGroup* FStore::FindOrAdmitStatsGroup(const FStatsKeyView& Key, const FAdmissionAnchors& Anchors)
{
	FStatsGroup* Overflow = FindOrAdmitOverflowStatsGroup();
	if (!Storage || Key.Key.Len() < 0 || Key.Key.Len() > FNormalizedLimits::MaxStringChars ||
		(Key.Key.Len() > 0 && !Key.Key.GetData()) || !ValidateBorrowedSource(Key.Key, Anchors))
	{
		Increment(State.OmittedStatsGroups);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return Overflow;
	}
	if (const FStatsGroup* Existing = FindStatsGroup(Key))
		return const_cast<FStatsGroup*>(Existing);
	const int32 NamedCapacity = Storage->Plan.StatsGroupCapacity - 1;
	int32 ClientGroups = 0;
	for (int32 Index = 0; Index < Storage->Plan.StatsIndexCapacity; ++Index)
		if (Storage->StatsIndex[Index].State == EStoreIndexState::Occupied && Storage->StatsIndex[Index].Slot() &&
			Storage->StatsIndex[Index].Slot()->Value.ClientId == Key.ClientId)
			++ClientGroups;
	if (Storage->NumStatsGroups - 1 >= NamedCapacity || ClientGroups >= FMath::Min(FNormalizedLimits::KeysPerClient, NamedCapacity))
	{
		Increment(State.OmittedStatsGroups);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return Overflow;
	}
	const uint32 Mask = uint32(Storage->Plan.StatsIndexCapacity - 1);
	const uint32 Start = HashStatsKey(Key);
	int32 IndexSlot = INDEX_NONE;
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Candidate = int32((Start + Offset) & Mask);
		if (Storage->StatsIndex[Candidate].State != EStoreIndexState::Occupied)
		{
			IndexSlot = Candidate;
			break;
		}
	}
	if (IndexSlot == INDEX_NONE)
	{
		Increment(State.OmittedStatsGroups);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return Overflow;
	}
	const bool bFixed = !Storage->bFirstNamedUsed;
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const auto ObjectBound = bFixed ? TOptional<SIZE_T>(0) : Allocator.Bound(sizeof(FStatsGroupSlot), alignof(FStatsGroupSlot));
	const SIZE_T TextRequest = (SIZE_T(Key.Key.Len()) + 1) * sizeof(TCHAR);
	const auto TextBound = Key.Key.IsEmpty() ? TOptional<SIZE_T>(0) : Allocator.Bound(TextRequest, alignof(TCHAR));
	if (!ObjectBound.IsSet() || !TextBound.IsSet())
	{
		Increment(State.UnsupportedAllocator);
		Increment(State.OmittedStatsGroups);
		return Overflow;
	}
	int64 Needed = int64(ObjectBound.GetValue());
	if (!AddChecked(Needed, int64(TextBound.GetValue()), MAX_int64) || !MakeAdmissionRoom({0, Needed, Anchors}))
	{
		Increment(State.OmittedStatsGroups);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return Overflow;
	}
	// The fixed candidate is not a second owner. Its complete object bytes
	// are already paid by SelfBound; only a real nonempty key is additional.
	FTicketedText CopiedKey;
	if (!CopyTextAdmitted(Key.Key, CopiedKey))
	{
		Increment(State.OmittedStatsGroups);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return Overflow;
	}
	FStatsGroupSlotPtr Heap;
	FStatsGroupSlot* Slot = bFixed ? &Storage->FirstNamed : nullptr;
	if (!bFixed)
	{
		auto Credit = FStoreCredit::Acquire(Budget, int64(ObjectBound.GetValue()));
		if (!Credit.IsSet())
		{
			Increment(State.OmittedStatsGroups);
			AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
			return Overflow;
		}
		void* Memory = Allocator.AllocateReserved(sizeof(FStatsGroupSlot), alignof(FStatsGroupSlot), ObjectBound.GetValue());
		if (!Memory)
		{
			Increment(State.UnsupportedAllocator);
			Increment(State.OmittedStatsGroups);
			return Overflow;
		}
		Heap.Reset(new (Memory) FStatsGroupSlot());
		Heap->ObjectCredit = MoveTemp(Credit.GetValue());
		Slot = Heap.Get();
	}
	check(Slot && !Slot->Key.Data && (bFixed ? Slot->ObjectCredit.GetAccount() == nullptr : Slot->ObjectCredit.GetAccount() != nullptr));
	Slot->Value = FStatsGroup{};
	Slot->Value.ScopeId = Key.ScopeId;
	Slot->Value.ClientId = Key.ClientId;
	Slot->Value.Endpoint = Key.Endpoint;
	Slot->Key = MoveTemp(CopiedKey);
	Slot->IndexSlot = IndexSlot;
	auto& Entry = Storage->StatsIndex[IndexSlot];
	Entry.FixedGroup = bFixed ? Slot : nullptr;
	Entry.Group = MoveTemp(Heap);
	Entry.State = EStoreIndexState::Occupied;
	Storage->bFirstNamedUsed |= bFixed;
	++Storage->NumStatsGroups;
	return &Slot->Value;
}
FStore::FLinkTargetEntry* FStore::FindLinkTarget(uint64 RequestId, bool bCreate)
{
	if (!Storage || Storage->Plan.LinkTargetCapacity <= 0)
		return nullptr;
	const uint32 Mask = uint32(Storage->Plan.LinkTargetCapacity - 1);
	const uint32 Start = HashRequestId(RequestId);
	int32 FirstDeleted = INDEX_NONE;
	const auto InitializeTarget = [&](int32 Slot) -> FLinkTargetEntry* {
		auto& NewTarget = Storage->LinkTargets[Slot];
		NewTarget.State = FStorage::EIndexState::Occupied;
		NewTarget.ToRequestId = RequestId;
		NewTarget.HeadSlot = NewTarget.TailSlot = INDEX_NONE;
		NewTarget.Count = 0;
		NewTarget.IndexSlot = Slot;
		return &NewTarget;
	};
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Candidate = int32((Start + Offset) & Mask);
		auto& Target = Storage->LinkTargets[Candidate];
		if (Target.State == FStorage::EIndexState::Empty)
		{
			if (!bCreate)
				return nullptr;
			return InitializeTarget(FirstDeleted != INDEX_NONE ? FirstDeleted : Candidate);
		}
		if (Target.State == FStorage::EIndexState::Deleted)
		{
			if (FirstDeleted == INDEX_NONE)
				FirstDeleted = Candidate;
			continue;
		}
		if (Target.ToRequestId == RequestId)
			return &Target;
	}
	return bCreate && FirstDeleted != INDEX_NONE ? InitializeTarget(FirstDeleted) : nullptr;
}
void FStore::RemoveLinkAt(int32 LinkSlot)
{
	check(Storage && LinkSlot >= 0 && LinkSlot < Storage->Plan.LinkCapacity);
	auto& Entry = Storage->Links[LinkSlot];
	check(Entry.bOccupied);
	auto& Forward = Storage->LinkForward[Entry.ForwardIndexSlot];
	Forward.State = FStorage::EIndexState::Deleted;
	Forward.LinkSlot = INDEX_NONE;
	if (Entry.TargetIndexSlot != INDEX_NONE)
	{
		auto& Target = Storage->LinkTargets[Entry.TargetIndexSlot];
		check(Target.ToRequestId == Entry.ToRequestId && Target.Count > 0);
		if (Entry.PrevForTarget != INDEX_NONE)
			Storage->Links[Entry.PrevForTarget].NextForTarget = Entry.NextForTarget;
		else
			Target.HeadSlot = Entry.NextForTarget;
		if (Entry.NextForTarget != INDEX_NONE)
			Storage->Links[Entry.NextForTarget].PrevForTarget = Entry.PrevForTarget;
		else
			Target.TailSlot = Entry.PrevForTarget;
		--Target.Count;
		if (Target.Count == 0)
		{
			Target.State = FStorage::EIndexState::Deleted;
			Target.ToRequestId = 0;
			Target.HeadSlot = Target.TailSlot = INDEX_NONE;
		}
	}
	if (Entry.PrevFifo != INDEX_NONE)
		Storage->Links[Entry.PrevFifo].NextFifo = Entry.NextFifo;
	else
		Storage->LinkHead = Entry.NextFifo;
	if (Entry.NextFifo != INDEX_NONE)
		Storage->Links[Entry.NextFifo].PrevFifo = Entry.PrevFifo;
	else
		Storage->LinkTail = Entry.PrevFifo;
	Entry.QueueId.Reset();
	const int32 PreviousFree = Storage->LinkFreeHead;
	Entry = FLinkEntry{};
	Entry.NextFree = PreviousFree;
	Storage->LinkFreeHead = LinkSlot;
	--Storage->NumLinks;
	Increment(RevisionValue);
}
bool FStore::HasLink(const FLinkSeed& Seed) const
{
	if (!Storage)
		return false;
	const uint32 Mask = uint32(Storage->Plan.LinkIndexCapacity - 1);
	const uint32 Start = HashLinkSeed(Seed);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const auto& Entry = Storage->LinkForward[int32((Start + Offset) & Mask)];
		if (Entry.State == FStorage::EIndexState::Empty)
			return false;
		if (Entry.State != FStorage::EIndexState::Occupied)
			continue;
		const auto& Link = Storage->Links[Entry.LinkSlot];
		if (Link.bOccupied && Link.FromRequestId == Seed.FromRequestId && Link.ToRequestId == Seed.ToRequestId &&
			Link.bAuth == Seed.bAuth && Link.QueueId.View() == Seed.QueueId)
			return true;
	}
	return false;
}
int32 FStore::NumLinksForTarget(uint64 RequestId) const
{
	if (!Storage)
		return 0;
	const uint32 Mask = uint32(Storage->Plan.LinkTargetCapacity - 1);
	const uint32 Start = HashRequestId(RequestId);
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const auto& Entry = Storage->LinkTargets[int32((Start + Offset) & Mask)];
		if (Entry.State == FStorage::EIndexState::Empty)
			return 0;
		if (Entry.State == FStorage::EIndexState::Occupied && Entry.ToRequestId == RequestId)
			return Entry.Count;
	}
	return 0;
}
ELinkAdmission FStore::TryAdmitLink(const FLinkSeed& Seed, const FAdmissionAnchors& Anchors)
{
	if (!Storage || Seed.FromRequestId == 0 || (Seed.ToRequestId == 0 && (Seed.bAuth || Seed.QueueId.IsEmpty())) ||
		Seed.QueueId.Len() < 0 || Seed.QueueId.Len() > FNormalizedLimits::MaxStringChars ||
		(Seed.QueueId.Len() > 0 && !Seed.QueueId.GetData()) || !ValidateBorrowedSource(Seed.QueueId, Anchors))
	{
		Increment(State.OmittedLinks);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return ELinkAdmission::Refused;
	}
	const uint32 Mask = uint32(Storage->Plan.LinkIndexCapacity - 1);
	const uint32 Start = HashLinkSeed(Seed);
	int32 ForwardSlot = INDEX_NONE;
	for (uint32 Offset = 0; Offset <= Mask; ++Offset)
	{
		const int32 Candidate = int32((Start + Offset) & Mask);
		const auto& Entry = Storage->LinkForward[Candidate];
		if (Entry.State == FStorage::EIndexState::Empty)
		{
			if (ForwardSlot == INDEX_NONE)
				ForwardSlot = Candidate;
			break;
		}
		if (Entry.State == FStorage::EIndexState::Deleted)
		{
			if (ForwardSlot == INDEX_NONE)
				ForwardSlot = Candidate;
			continue;
		}
		const auto& Link = Storage->Links[Entry.LinkSlot];
		if (Link.bOccupied && Link.FromRequestId == Seed.FromRequestId && Link.ToRequestId == Seed.ToRequestId &&
			Link.bAuth == Seed.bAuth && Link.QueueId.View() == Seed.QueueId)
		{
			return ELinkAdmission::AlreadyPresent;
		}
	}
	if (ForwardSlot == INDEX_NONE)
	{
		Increment(State.OmittedLinks);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return ELinkAdmission::Refused;
	}
	FAllocationAdapter& Allocator = Budget->Lifetime->Allocator;
	const SIZE_T TextRequest = (SIZE_T(Seed.QueueId.Len()) + 1) * sizeof(TCHAR);
	const auto TextBound = Seed.QueueId.IsEmpty() ? TOptional<SIZE_T>(0) : Allocator.Bound(TextRequest, alignof(TCHAR));
	if (!TextBound.IsSet() || !MakeAdmissionRoom({0, int64(TextBound.GetValue()), Anchors}))
	{
		Increment(State.OmittedLinks);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return ELinkAdmission::Refused;
	}
	FTicketedText QueueId;
	if (!CopyTextAdmitted(Seed.QueueId, QueueId))
	{
		Increment(State.OmittedLinks);
		AddObservation(State.MetadataOmitted, 1, State.bLossCountersSaturated);
		return ELinkAdmission::Refused;
	}
	bool bReplaced = false;
	if (Storage->NumLinks >= Storage->Plan.LinkCapacity)
	{
		RemoveLinkAt(Storage->LinkHead);
		bReplaced = true;
	}
	if (auto* Target = Seed.ToRequestId != 0 ? FindLinkTarget(Seed.ToRequestId, false) : nullptr)
	{
		const int32 TargetLimit = FMath::Min(FNormalizedLimits::LinksPerTarget, Storage->Plan.LinkCapacity);
		if (Target->Count >= TargetLimit)
		{
			RemoveLinkAt(Target->HeadSlot);
			bReplaced = true;
		}
	}
	auto* Target = Seed.ToRequestId != 0 ? FindLinkTarget(Seed.ToRequestId, true) : nullptr;
	check(Seed.ToRequestId == 0 || Target);
	int32 Slot = Storage->LinkFreeHead;
	if (Slot != INDEX_NONE)
		Storage->LinkFreeHead = Storage->Links[Slot].NextFree;
	else
		Slot = Storage->NumLinkSlotsUsed++;
	check(Slot >= 0 && Slot < Storage->Plan.LinkCapacity);
	auto& Entry = Storage->Links[Slot];
	Entry.FromRequestId = Seed.FromRequestId;
	Entry.ToRequestId = Seed.ToRequestId;
	Entry.QueueId = MoveTemp(QueueId);
	Entry.bAuth = Seed.bAuth;
	Entry.bTargetEvicted = false;
	Entry.bOccupied = true;
	Entry.ForwardIndexSlot = ForwardSlot;
	Entry.TargetIndexSlot = Target ? Target->IndexSlot : INDEX_NONE;
	Entry.PrevFifo = Storage->LinkTail;
	Entry.NextFifo = INDEX_NONE;
	Entry.PrevForTarget = Target ? Target->TailSlot : INDEX_NONE;
	Entry.NextForTarget = INDEX_NONE;
	Entry.NextFree = INDEX_NONE;
	if (Storage->LinkTail != INDEX_NONE)
		Storage->Links[Storage->LinkTail].NextFifo = Slot;
	else
		Storage->LinkHead = Slot;
	Storage->LinkTail = Slot;
	if (Target)
	{
		if (Target->TailSlot != INDEX_NONE)
			Storage->Links[Target->TailSlot].NextForTarget = Slot;
		else
			Target->HeadSlot = Slot;
		Target->TailSlot = Slot;
		++Target->Count;
	}
	Storage->LinkForward[ForwardSlot].State = FStorage::EIndexState::Occupied;
	Storage->LinkForward[ForwardSlot].LinkSlot = Slot;
	++Storage->NumLinks;
	Increment(RevisionValue);
	return bReplaced ? ELinkAdmission::ReplacedOldest : ELinkAdmission::Added;
}
void FStore::ClearLinks()
{
	if (!Storage)
		return;
	for (int32 Index = 0; Index < Storage->Plan.LinkCapacity; ++Index)
	{
		Storage->Links[Index].QueueId.Reset();
		Storage->Links[Index] = FLinkEntry{};
	}
	for (int32 Index = 0; Index < Storage->Plan.LinkIndexCapacity; ++Index)
		Storage->LinkForward[Index] = FLinkForwardEntry{};
	for (int32 Index = 0; Index < Storage->Plan.LinkTargetCapacity; ++Index)
		Storage->LinkTargets[Index] = FLinkTargetEntry{};
	Storage->NumLinkSlotsUsed = Storage->NumLinks = 0;
	Storage->LinkFreeHead = Storage->LinkHead = Storage->LinkTail = INDEX_NONE;
}
void FStore::ClearStats()
{
	if (!Storage)
		return;
	for (int32 Index = 0; Index < Storage->Plan.StatsIndexCapacity; ++Index)
	{
		Storage->StatsIndex[Index].Group.Reset();
		Storage->StatsIndex[Index].FixedGroup = nullptr;
		Storage->StatsIndex[Index].State = FStorage::EIndexState::Empty;
	}
	check(!Storage->FirstNamed.ObjectCredit.GetAccount());
	Storage->FirstNamed.Key.Reset();
	Storage->FirstNamed.Value = FStatsGroup{};
	Storage->FirstNamed.IndexSlot = INDEX_NONE;
	Storage->bFirstNamedUsed = false;
	Storage->NumStatsGroups = Storage->OverflowStats ? 1 : 0;
	if (Storage->OverflowStats)
	{
		Storage->OverflowStats->Value = FStatsGroup{};
		Storage->OverflowStats->Value.bOverflow = true;
		Storage->OverflowStats->Key.Reset();
	}
}
bool FStore::MeasureMutableSnapshot(FSnapshotBuilder& Builder, const FRow& Row) const
{
	bool ChannelsMeasured=true; VisitSocketChannels(&Row,[&](const FVaRestInspectorPacketView& P) { if (ChannelsMeasured) ChannelsMeasured=Builder.MeasureSocketChannel(P); });
	if (!ChannelsMeasured) return false;
	for (int32 I=0;I<Row.NumSocketAttempts;++I)
	{
		FPacketFixed Fallback[3]; const auto V=SocketAttemptView(Row.SocketAttempts[I]->Value,Row.Key.Id,Fallback); if (!Builder.MeasureSocketAttempt(V)) return false;
	}
	for (int32 I=0;I<Row.SocketFrames.Num();++I)
	{
		const auto& Slot=Row.SocketFrames.At(I); FPacketFixed Fallback; const auto V=SocketFrameView(Slot,Row.Key.Id,Fallback);
		if (!Builder.MeasureSocketFrame(V,Slot.Metadata ? &Slot.Metadata->Get().Excerpt() : nullptr,Slot.Excerpt ? Slot.Excerpt->View() : FVaRestInspectorPacketView(),Slot.Excerpt ? &Slot.Excerpt->Get().Excerpt() : nullptr)) return false;
	}
	if (!Builder.MeasureDispatches(Row.NumDispatches) ||
		!Builder.MeasureNotes(Row.Notes.IsAllocated() ? FNormalizedLimits::NoteSlots : 0) ||
		!Builder.MeasureTimeline(Row.Timeline.IsAllocated() ? FNormalizedLimits::TimelineSlots : 0))
		return false;
	if (Row.Started && !Builder.MeasurePacket(Row.Started->View(), &Row.Started->Get().Excerpt()))
		return false;
	if (Row.Completed && Row.Value.CompletedMetadataState != EVaRestInspectorDetailState::MetadataOmitted &&
		!Builder.MeasurePacket(Row.Completed->View(), &Row.Completed->Get().Excerpt()))
		return false;
	if (Row.RequestExcerpt && !Builder.MeasurePacket(Row.RequestExcerpt->View(), &Row.RequestExcerpt->Get().Excerpt()))
		return false;
	if (Row.Marker && !Builder.MeasurePacket(Row.Marker->View(), nullptr))
		return false;
	if (Row.Notes.IsAllocated())
		for (int32 Index = 0; Index < FNormalizedLimits::NoteSlots; ++Index)
			if (Row.Notes[Index].Owner && !Builder.MeasurePacket(Row.Notes[Index].Owner->View(), &Row.Notes[Index].Owner->Get().Excerpt()))
				return false;
	const FDispatchHeaderOwner* HeaderOwners[16] = {};
	int32 NumHeaders = 0;
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
	{
		const FDispatchSlot& Slot = *Row.Dispatches[Index];
		if (Slot.Ended && !Builder.MeasurePacket(Slot.Ended->View(), &Slot.Ended->Get().Excerpt()))
			return false;
		if (Slot.ResponseExcerpt && !Builder.MeasurePacket(Slot.ResponseExcerpt->View(), &Slot.ResponseExcerpt->Get().Excerpt()))
			return false;
		if (!Slot.Headers)
			continue;
		int32 Header = 0;
		while (Header < NumHeaders && HeaderOwners[Header] != Slot.Headers.Get())
			++Header;
		if (Header == NumHeaders)
			HeaderOwners[NumHeaders++] = Slot.Headers.Get();
	}
	if (!Builder.MeasureHeaders(NumHeaders))
		return false;
	for (int32 Index = 0; Index < NumHeaders; ++Index)
		if (!Builder.MeasurePacket(HeaderOwners[Index]->View(), nullptr))
			return false;
	return true;
}
bool FStore::ConstructMutableSnapshot(FSnapshotBuilder& Builder, const FRow& Row, FSnapshotRowCopy& Copy) const
{
	Copy.Value = Row.Value;
	Copy.Value.SocketReaderSource = nullptr; Copy.Value.SocketAttemptReader = nullptr; Copy.Value.SocketFrameReader = nullptr; Copy.Value.SocketChannelReader = nullptr;
	Copy.Value.Started = {};
	Copy.Value.Completed = {};
	Copy.Value.Marker = {};
	Copy.Value.Dispatches = {};
	Copy.Value.DispatchEvents = {};
	Copy.Value.Notes = {};
	Copy.Value.Excerpts = {};
	Copy.Value.Timeline = {};
	Copy.Value.ScopeLabel = {};
	Copy.Value.ClientLabel = {};
	bool ChannelsConstructed=true; VisitSocketChannels(&Row,[&](const FVaRestInspectorPacketView& P) { if (ChannelsConstructed) ChannelsConstructed=Builder.ConstructSocketChannel(Copy,P); });
	if (!ChannelsConstructed) return false;
	for (int32 I=0;I<Row.NumSocketAttempts;++I)
	{
		FPacketFixed Fallback[3]; const auto V=SocketAttemptView(Row.SocketAttempts[I]->Value,Row.Key.Id,Fallback); if (!Builder.ConstructSocketAttempt(Copy,V)) return false;
	}
	for (int32 I=0;I<Row.SocketFrames.Num();++I)
	{
		const auto& Slot=Row.SocketFrames.At(I); FPacketFixed Fallback; const auto V=SocketFrameView(Slot,Row.Key.Id,Fallback);
		if (!Builder.ConstructSocketFrame(Copy,V,Slot.Metadata ? &Slot.Metadata->Get().Excerpt() : nullptr,Slot.Excerpt ? Slot.Excerpt->View() : FVaRestInspectorPacketView(),Slot.Excerpt ? &Slot.Excerpt->Get().Excerpt() : nullptr)) return false;
	}
	Copy.Evidence = Row.Evidence;
	Copy.PresenceStamp = Row.PresenceStamp;
	Copy.IndexSlot = Row.IndexSlot;
	Copy.DeadlineIndex = Row.DeadlineIndex;
	Copy.CompletionFixed = Row.CompletionFixed;
	Copy.NoteHead = Row.NoteHead;
	Copy.NumNotes = Row.NumNotes;
	Copy.TimelineHead = Row.TimelineHead;
	Copy.NumTimeline = Row.NumTimeline;
	Copy.NextNoteSerial = Row.NextNoteSerial;
	Copy.PreviousDispatchSlot = Row.PreviousDispatchSlot;
	if (Row.Started)
	{
		Copy.bHasStarted = true;
		if (!Builder.ConstructPacket(Row.Started->View(), &Row.Started->Get().Excerpt(), Copy.Started))
			return false;
	}
	if (Row.Completed && Row.Value.CompletedMetadataState != EVaRestInspectorDetailState::MetadataOmitted)
	{
		Copy.bHasCompletedOwner = true;
		if (!Builder.ConstructPacket(Row.Completed->View(), &Row.Completed->Get().Excerpt(), Copy.Completed))
			return false;
	}
	if (Row.RequestExcerpt)
	{
		Copy.bHasRequestExcerpt = true;
		if (!Builder.ConstructPacket(Row.RequestExcerpt->View(), &Row.RequestExcerpt->Get().Excerpt(), Copy.RequestExcerpt))
			return false;
	}
	if (Row.Marker)
	{
		Copy.bHasMarker = true;
		if (!Builder.ConstructPacket(Row.Marker->View(), nullptr, Copy.Marker))
			return false;
	}
	if (!Builder.ConstructTimeline(Copy, Row.Timeline.IsAllocated() ? FNormalizedLimits::TimelineSlots : 0))
		return false;
	for (int32 Index = 0; Index < Copy.TimelineSlots; ++Index)
	{
		Copy.Timeline[Index].Value = Row.Timeline[Index].Value;
		Copy.Timeline[Index].NoteSerial = Row.Timeline[Index].NoteSerial;
	}
	if (!Builder.ConstructNotes(Copy, Row.Notes.IsAllocated() ? FNormalizedLimits::NoteSlots : 0))
		return false;
	for (int32 Index = 0; Index < Copy.NoteSlots; ++Index)
	{
		Copy.Notes[Index].Serial = Row.Notes[Index].Serial;
		if (Row.Notes[Index].Owner && !Builder.ConstructPacket(Row.Notes[Index].Owner->View(), &Row.Notes[Index].Owner->Get().Excerpt(), Copy.Notes[Index].Packet))
			return false;
	}
	const FDispatchHeaderOwner* HeaderOwners[16] = {};
	int32 NumHeaders = 0;
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
	{
		const auto& Headers = Row.Dispatches[Index]->Headers;
		if (!Headers)
			continue;
		int32 Header = 0;
		while (Header < NumHeaders && HeaderOwners[Header] != Headers.Get())
			++Header;
		if (Header == NumHeaders)
			HeaderOwners[NumHeaders++] = Headers.Get();
	}
	if (!Builder.ConstructHeaders(Copy, NumHeaders))
		return false;
	for (int32 Index = 0; Index < NumHeaders; ++Index)
		if (!Builder.ConstructPacket(HeaderOwners[Index]->View(), nullptr, Copy.Headers[Index]))
			return false;
	if (!Builder.ConstructDispatches(Copy, Row.NumDispatches))
		return false;
	for (int32 Index = 0; Index < Row.NumDispatches; ++Index)
	{
		const FDispatchSlot& Source = *Row.Dispatches[Index];
		FSnapshotDispatch& Target = Copy.Dispatches[Index];
		Target.DispatchId = Source.DispatchId;
		Target.Attempt = Source.Attempt;
		Target.bHasDispatched = Source.bHasDispatched;
		Target.bHasEnded = Source.bHasEnded;
		Target.DispatchedFixed = Source.DispatchedFixed;
		Target.EndedFixed = Source.EndedFixed;
		Target.HeadersState = Source.HeadersState;
		Target.ResponseExcerptState = Source.ResponseExcerptState;
		if (Source.bHasEnded)
		{
			if (Source.Ended)
			{
				if (!Builder.ConstructPacket(Source.Ended->View(), &Source.Ended->Get().Excerpt(), Target.Ended))
					return false;
			}
			else
				Builder.ConstructScalarPacket(Source.EndedFixed, Target.Ended);
		}
		if (Source.ResponseExcerpt && !Builder.ConstructPacket(Source.ResponseExcerpt->View(), &Source.ResponseExcerpt->Get().Excerpt(), Target.ResponseExcerpt))
			return false;
		if (Source.Headers)
			for (int32 Header = 0; Header < NumHeaders; ++Header)
				if (HeaderOwners[Header] == Source.Headers.Get())
				{
					Target.HeaderIndex = Header;
					break;
				}
	}
	return true;
}
bool FStore::MeasureSnapshot(FSnapshotBuilder& Builder) const
{
	if (!Builder.Begin(*this, Storage->NumRows))
		return false;
	bool bMeasured = true;
	ForEachRow([&](FRow& Row) {
		if (!bMeasured)
			return;
		const FStringView Label = RowClientLabel(Row);
		if (ShouldShareRow(Row))
			bMeasured = Builder.MeasureSealedRow(Label, ScopeLabel(Row.Value.ScopeId));
		else
			bMeasured = Builder.MeasureMutableRow(Label, ScopeLabel(Row.Value.ScopeId)) && MeasureMutableSnapshot(Builder, Row);
	});
	if (bMeasured) bMeasured=Builder.MeasureSocketStats(Storage->NumSocketStats);
	if (bMeasured)
		bMeasured = Builder.MeasureStats(Storage->NumStatsGroups);
	int32 NumMeasuredStats = 0;
	const auto MeasureGroup = [&](const FStatsGroupSlot* Group) {
		if (!Group)
			return;
		if (bMeasured)
			bMeasured = Builder.MeasureStatsGroup(*Group);
		++NumMeasuredStats;
	};
	MeasureGroup(Storage->OverflowStats.Get());
	for (int32 Index = 0; Index < Storage->Plan.StatsIndexCapacity; ++Index)
		MeasureGroup(Storage->StatsIndex[Index].Slot());
	if (bMeasured)
		bMeasured = Builder.MeasureLinks(Storage->NumLinks);
	int32 NumMeasuredLinks = 0;
	for (int32 Slot = Storage->LinkHead; Slot != INDEX_NONE; Slot = Storage->Links[Slot].NextFifo)
	{
		const auto& Link = Storage->Links[Slot];
		if (bMeasured)
			bMeasured = Builder.MeasureLink({Link.FromRequestId, Link.ToRequestId, Link.QueueId.View(), Link.bAuth,
				Link.ToRequestId != 0 && !Find(Link.ToRequestId) && IsIdRetained(Link.ToRequestId)});
		++NumMeasuredLinks;
	}
	if (NumMeasuredStats != Storage->NumStatsGroups || NumMeasuredLinks != Storage->NumLinks || !bMeasured || !Builder.FinishMeasurement())
		return false;
	return true;
}
bool FStore::MeasureSnapshotCosts(int64& Outer, int64& Nested) const
{
	check(IsInGameThread());
	if (!Storage || !Budget || bEnumerating)
		return false;
	RefreshLossWitness();
	FSnapshotBuilder Builder;
	return MeasureSnapshot(Builder) && Builder.MeasuredCosts(Outer, Nested);
}
void FStore::NoteUnsupportedPublicStrings() const
{
	check(Budget);
	Budget->PublicStringsUnsupported.store(true, std::memory_order_release);
	Increment(State.UnsupportedAllocator);
}
bool FStore::TrySnapshot(TSharedPtr<const FVaRestInspectorSnapshot, ESPMode::ThreadSafe>& Out) const
{
	if (ProductionDomain && ProductionDomain->Identity.DomainPhase==EDomainPhase::Recreating) return false;
	check(IsInGameThread());
	if (!Storage || !Budget || !Budget->Lifetime ||
		!HasInspectorControllerCalibration<FRow>(*Budget->Lifetime) ||
		!HasInspectorControllerCalibration<FDispatchHeaderOwner>(*Budget->Lifetime) ||
		!HasInspectorControllerCalibration<FVaRestInspectorSnapshot>(*Budget->Lifetime))
		return false;
	if (bEnumerating && !bLossDirty)
	{
		// Only the first dirty transition needs a row mutation outside enumeration.
		const uint64 Current = LossWitness ? LossWitness->LossEpoch.load(std::memory_order_acquire) : MAX_uint64;
		if (!bLossWitnessBound || Current == MAX_uint64 || Current != GenerationLossEpoch)
			return false;
	}
	RefreshLossWitness();
	FSnapshotBuilder Builder;
	const auto NoteFailure = [this, &Builder]() {
		if (Builder.HasUnsupportedPublicStrings())
			NoteUnsupportedPublicStrings();
	};
	if (!MeasureSnapshot(Builder) || !Builder.Reserve())
	{
		NoteFailure();
		return false;
	}
	bool bConstructed = true;
	ForEachRow([&](FRow& Row) {
		if (!bConstructed)
			return;
		const auto& Entry = Storage->Index[Row.IndexSlot];
		const FStringView Label = RowClientLabel(Row);
		if (ShouldShareRow(Row))
		{
			TSharedPtr<const FRow, ESPMode::ThreadSafe> Owner = Entry.Row;
			bConstructed = Builder.ConstructSealedEntry(Owner, Label, ScopeLabel(Row.Value.ScopeId));
		}
		else
		{
			FSnapshotRowCopy* Copy = Builder.ConstructMutableRow();
			bConstructed = Copy && ConstructMutableSnapshot(Builder, Row, *Copy) && Builder.ConstructMutableEntry(Copy, Label, ScopeLabel(Row.Value.ScopeId));
		}
	});
	if (bConstructed) bConstructed=Builder.ConstructSocketStats(Storage->NumSocketStats);
	for (int32 I=0;bConstructed && I<Storage->NumSocketStats;++I) bConstructed=Builder.ConstructSocketStatsGroup(Storage->SocketStats[I].Value,I);
	if (bConstructed)
		bConstructed = Builder.ConstructStats(Storage->NumStatsGroups);
	int32 NumConstructedStats = 0;
	const auto ConstructGroup = [&](const FStatsGroupSlot* Group) {
		if (!Group)
			return;
		if (bConstructed)
			bConstructed = Builder.ConstructStatsGroup(*Group, NumConstructedStats);
		++NumConstructedStats;
	};
	ConstructGroup(Storage->OverflowStats.Get());
	for (int32 Index = 0; Index < Storage->Plan.StatsIndexCapacity; ++Index)
		ConstructGroup(Storage->StatsIndex[Index].Slot());
	if (NumConstructedStats != Storage->NumStatsGroups)
		bConstructed = false;
	if (bConstructed)
		bConstructed = Builder.ConstructLinks(Storage->NumLinks);
	int32 NumConstructedLinks = 0;
	for (int32 Slot = Storage->LinkHead; Slot != INDEX_NONE; Slot = Storage->Links[Slot].NextFifo)
	{
		const auto& Link = Storage->Links[Slot];
		if (bConstructed)
			bConstructed = Builder.ConstructLink({Link.FromRequestId, Link.ToRequestId, Link.QueueId.View(), Link.bAuth,
				Link.ToRequestId != 0 && !Find(Link.ToRequestId) && IsIdRetained(Link.ToRequestId)}, NumConstructedLinks);
		++NumConstructedLinks;
	}
	if (NumConstructedLinks != Storage->NumLinks)
		bConstructed = false;
	if (!bConstructed || !Builder.Publish(Out))
	{
		NoteFailure();
		return false;
	}
	return true;
}
void FStore::VisitImmutableRow(const FRow& Row, FStringView Label, TFunctionRef<void(const FVaRestInspectorRecordView&)> Visitor, FStringView Scope)
{
	FVaRestInspectorRecordView View = Row.Value;
	View.Started = {};
	View.Completed = {};
	View.Marker = {};
	if (Row.Started)
		View.Started = Row.Started->View();
	if (Row.Completed)
		View.Completed = Row.Completed->View();
	else if (Row.Value.bActualCompletionObserved)
		View.Completed.Fixed = &Row.CompletionFixed;
	if (Row.Marker)
		View.Marker = Row.Marker->View();
	// All composition is visitor-local. Persistent row state never borrows
	// these arrays, and shared header backing keeps its initialized extent.
	FPacketFixed DispatchFixed[16];
	FVaRestInspectorDispatchView DispatchViews[16];
	FVaRestInspectorPacketView DispatchEvents[32], Excerpts[17];
	FVaRestInspectorPacketView Notes[FNormalizedLimits::NoteSlots];
	FVaRestInspectorTimelineEntry Timeline[FNormalizedLimits::TimelineSlots];
	int32 NumEvents = 0, NumExcerpts = 0;
	for (int32 NoteIndex = 0; NoteIndex < Row.NumNotes; ++NoteIndex)
		Notes[NoteIndex] = Row.Notes[(Row.NoteHead + NoteIndex) % FNormalizedLimits::NoteSlots].Owner->View();
	for (int32 TimelineIndex = 0; TimelineIndex < Row.NumTimeline; ++TimelineIndex)
		Timeline[TimelineIndex] = Row.Timeline[(Row.TimelineHead + TimelineIndex) % FNormalizedLimits::TimelineSlots].Value;
	View.Notes = {Notes, Row.NumNotes};
	View.Timeline = {Timeline, Row.NumTimeline};
	if (Row.RequestExcerpt)
		Excerpts[NumExcerpts++] = Row.RequestExcerpt->View();
	for (int32 DispatchIndex = 0; DispatchIndex < Row.NumDispatches; ++DispatchIndex)
	{
		const FDispatchSlot& Slot = *Row.Dispatches[DispatchIndex];
		auto& Dispatch = DispatchViews[DispatchIndex];
		Dispatch.DispatchId = Slot.DispatchId;
		Dispatch.Attempt = Slot.Attempt;
		Dispatch.bHasDispatched = Slot.bHasDispatched;
		Dispatch.bHasEnded = Slot.bHasEnded;
		Dispatch.HeadersState = Slot.HeadersState;
		Dispatch.ResponseExcerptState = Slot.ResponseExcerptState;
		if (Slot.bHasDispatched)
		{
			auto& Fixed = DispatchFixed[DispatchIndex];
			Fixed = Slot.DispatchedFixed;
			Dispatch.Dispatched.Fixed = &Fixed;
			if (Slot.Headers)
			{
				const auto Headers = Slot.Headers->View();
				Fixed.Headers = Headers.Fixed->Headers;
				Dispatch.Dispatched.Backing = Headers.Backing;
			}
			Dispatch.AttemptStart = Fixed.Scalars.AttemptStart;
			Dispatch.DispatchAt = Fixed.Header.Time;
			Dispatch.GapKind = Fixed.Scalars.GapKind;
			Dispatch.GapSeconds = Fixed.Scalars.GapSeconds;
			DispatchEvents[NumEvents++] = Dispatch.Dispatched;
		}
		if (Slot.bHasEnded)
		{
			if (Slot.Ended)
				Dispatch.Ended = Slot.Ended->View();
			else
				Dispatch.Ended.Fixed = &Slot.EndedFixed;
			Dispatch.UploadDoneAt = Slot.EndedFixed.Scalars.UploadDoneAt;
			Dispatch.StatusAt = Slot.EndedFixed.Scalars.StatusAt;
			Dispatch.TransportDoneAt = Slot.EndedFixed.Scalars.TransportDoneAt;
			DispatchEvents[NumEvents++] = Dispatch.Ended;
		}
		if (Slot.ResponseExcerpt)
		{
			Dispatch.ResponseExcerpt = Slot.ResponseExcerpt->View();
			Excerpts[NumExcerpts++] = Dispatch.ResponseExcerpt;
		}
		DeriveDispatchPhases(Dispatch);
	}
	View.Dispatches = {DispatchViews, Row.NumDispatches};
	View.DispatchEvents = {DispatchEvents, NumEvents};
	View.Excerpts = {Excerpts, NumExcerpts};
	if (View.Kind==EVaRestInspectorRecordKind::Socket)
	{
		View.SocketReaderSource=&Row; View.SocketAttemptReader=&FStore::VisitSocketAttempts; View.SocketFrameReader=&FStore::VisitSocketFrames; View.SocketChannelReader=&FStore::VisitSocketChannels;
		View.SocketFramesRetained=Row.SocketFrames.Num();
	}
	View.ScopeLabel = View.bContextKnown ? (View.ScopeId==0 ? FStringView(TEXT("Process")) : Scope) : FStringView();
	View.ClientLabel = View.bContextKnown && View.Kind == EVaRestInspectorRecordKind::Http ? Label : FStringView();
	Visitor(View);
}
bool FStore::ForEachRecord(TFunctionRef<void(const FVaRestInspectorRecordView&)> Visitor) const
{
	check(IsInGameThread());
	if (!Storage || bEnumerating)
		return false;
	RefreshLossWitness();
	bEnumerating = true;
	ON_SCOPE_EXIT
	{
		bEnumerating = false;
		const_cast<FStore*>(this)->FlushDeferred();
	};
	ForEachRow([&](FRow& Row) {
		VisitImmutableRow(Row, RowClientLabel(Row), Visitor, ScopeLabel(Row.Value.ScopeId));
	});
	return true;
}
bool FStore::ForEachLink(TFunctionRef<void(const FVaRestInspectorLinkView&)> Visitor) const
{
 check(IsInGameThread()); if (!Storage || bEnumerating) return false;
 bEnumerating=true;
 ON_SCOPE_EXIT { bEnumerating=false; const_cast<FStore*>(this)->FlushDeferred(); };
 for (int32 Slot=Storage->LinkHead;Slot!=INDEX_NONE;Slot=Storage->Links[Slot].NextFifo)
 {
  const auto& L=Storage->Links[Slot];
  const FVaRestInspectorLinkView View{L.FromRequestId,L.ToRequestId,L.QueueId.View(),L.bAuth,L.ToRequestId!=0 && !Find(L.ToRequestId) && IsIdRetained(L.ToRequestId)};
  Visitor(View);
 }
 return true;
}
FVaRestInspectorDiagnostics FStore::Diagnostics() const
{
	check(IsInGameThread());
	RecordCumulativeDiagnostics();
	FVaRestInspectorDiagnostics Result = State;
	if (Budget)
	{
		Result.StoreBytes = Budget->UsedBytes.load();
		Result.StorePeakBytes = Budget->PeakBytes.load();
		Result.SnapshotControllers = int32(Budget->SnapshotControllers.load());
	}
 if (ProductionDomain)
 { Result.StoreBytes=ProductionDomain->StoreTotal.load(); Result.StorePeakBytes=ProductionDomain->StorePeak.load(); Result.PendingBytes=ProductionDomain->PendingTotal.load(); Result.PendingPeakBytes=ProductionDomain->PendingPeak.load(); }
 if (Storage)
 {
  const auto Add=[&](uint64& To,uint64 Value) { AddObservation(To,Value,Result.bObservedBytesPartial); };
  const auto Http=[&](const FStatsGroupSlot* Slot)
  {
   if (!Slot) return; const auto& G=Slot->Value; Add(Result.ObservedBytesUp,G.WireBytesUp); Add(Result.ObservedBytesDown,G.WireBytesDown);
   Result.bObservedBytesPartial|=G.bWireBytesUnknown || G.bSaturated || G.Partial>0 || G.Incomplete>0;
  };
  Http(Storage->OverflowStats.Get()); for (int32 I=0;I<Storage->Plan.StatsIndexCapacity;++I) Http(Storage->StatsIndex[I].Slot());
  for (int32 I=0;I<Storage->NumSocketStats;++I)
  { const auto& G=Storage->SocketStats[I].Value; Add(Result.ObservedBytesUp,G.BytesUp); Add(Result.ObservedBytesDown,G.BytesDown); Result.bObservedBytesPartial|=G.bPartial || G.bSaturated; }
  Result.bObservedBytesPartial|=Result.DroppedEvents>0 || Result.OmittedStatsGroups>0;
 }
	return Result;
}

bool FStore::CalibrateRows(FAllocationLifetime& L,FReservationDomain& D)
{
 using R=SharedPointerInternals::TReferenceControllerWithDeleter<FRow,TInspectorDeleter<FRow>,ESPMode::ThreadSafe>;
 using H=SharedPointerInternals::TReferenceControllerWithDeleter<FDispatchHeaderOwner,TInspectorDeleter<FDispatchHeaderOwner>,ESPMode::ThreadSafe>;
 using S=SharedPointerInternals::TReferenceControllerWithDeleter<FVaRestInspectorSnapshot,TInspectorDeleter<FVaRestInspectorSnapshot>,ESPMode::ThreadSafe>;
 static_assert(sizeof(R)==sizeof(H) && sizeof(R)==sizeof(S)); static_assert(alignof(R)==alignof(H) && alignof(R)==alignof(S));
 if (!L.Allocator.Calibrate(D,EControllerShape::Row,sizeof(R),alignof(R))) return false;
 D.Identity.Certificates[uint8(EControllerShape::DispatchHeader)]=D.Identity.Certificates[uint8(EControllerShape::Row)];
 D.Identity.Certificates[uint8(EControllerShape::Snapshot)]=D.Identity.Certificates[uint8(EControllerShape::Row)];
 return HasInspectorControllerCalibration<FRow>(L) && HasInspectorControllerCalibration<FDispatchHeaderOwner>(L) && HasInspectorControllerCalibration<FVaRestInspectorSnapshot>(L);
}
FStore::FPreparedAccountChange::FPreparedAccountChange()=default;
FStore::FPreparedAccountChange::~FPreparedAccountChange() { Storage.Reset(); Control.Reset(); Pending.Reset(); Budget.SafeRelease(); }
FStore::FPreparedAccountChange::FPreparedAccountChange(FPreparedAccountChange&& O) noexcept
 : Effective(O.Effective),Plan(O.Plan),Storage(MoveTemp(O.Storage)),Budget(MoveTemp(O.Budget)),Pending(MoveTemp(O.Pending)),Control(MoveTemp(O.Control)),BankSerial(O.BankSerial) {}
TOptional<FStore::FPreparedAccountChange> FStore::PrepareAccountChange(const FNormalizedLimits& E,TRefCountPtr<FBudgetAccount> A,TSharedRef<FPendingAccount,ESPMode::ThreadSafe> P,FRecreationStagingPermit& Permit)
{
 check(IsInGameThread());
 if (Storage || Budget || bEnumerating || !A || !A->Domain || !Permit.Valid(*A->Domain,A->Bank) || A->Domain!=P->Domain || A->Domain->Identity.DomainPhase!=EDomainPhase::Recreating || A->Domain->GateWord.load()!=FReservationDomain::ClosedBit) return {};
 FPreparedAccountChange Prepared; Prepared.Effective=E; Prepared.Budget=A; Prepared.Pending=P; Prepared.BankSerial=A->Domain->Identity.Banks[A->Bank].Serial;
 Prepared.Control.Emplace(*A); Prepared.Plan=MeasureStoragePlan(E,*A);
 EStorageFailure Failure=EStorageFailure::None;
 if (!Prepared.Plan.bSupported || !Prepared.Plan.bFits || !BuildStorage(E,A,Prepared.Storage,Failure)) { if (Failure==EStorageFailure::Unsupported) Increment(State.UnsupportedAllocator); else Increment(State.RefusedRows); return {}; }
 return TOptional<FPreparedAccountChange>(MoveTemp(Prepared));
}
void FStore::CommitAccountChange(FPreparedAccountChange&& P,FRootQuiescenceProof&& Proof) noexcept
{
 check(!bEnumerating && !Storage && !Budget && P.Storage && P.Budget && P.Pending);
 check(Proof.Permit && Proof.Permit->Valid(*P.Budget->Domain,P.Budget->Bank));
 check(P.Budget->Domain && P.Budget->Domain->Identity.DomainPhase==EDomainPhase::Recreating && P.Budget->Domain->GateWord.load()==FReservationDomain::ClosedBit);
 Limits=P.Effective; RequestedLimits=P.Effective; Storage=MoveTemp(P.Storage); Budget=MoveTemp(P.Budget);
 OriginatingPending=P.Pending; OriginatingAccountIdentity=Budget->Identity; bOriginatingPendingBound=true;
 LossWitness=P.Pending; bLossWitnessBound=true; GenerationLossEpoch=LossWitness->LossEpoch.load(); bLossDirty=true;
 State.EffectiveStoreLimit=Limits.StoreBytes; State.RequestedStoreLimit=Limits.StoreBytes; State.bPendingLimits=false;
}
uint32 FStore::DescribeTypes(FTypeLayoutRow* Out,uint32 Capacity)
{
 using R=SharedPointerInternals::TReferenceControllerWithDeleter<FRow,TInspectorDeleter<FRow>,ESPMode::ThreadSafe>;
 using H=SharedPointerInternals::TReferenceControllerWithDeleter<FDispatchHeaderOwner,TInspectorDeleter<FDispatchHeaderOwner>,ESPMode::ThreadSafe>;
 using S=SharedPointerInternals::TReferenceControllerWithDeleter<FVaRestInspectorSnapshot,TInspectorDeleter<FVaRestInspectorSnapshot>,ESPMode::ThreadSafe>;
 const FTypeLayoutRow Rows[]={{TEXT("StoreRow"),sizeof(FRow),alignof(FRow),sizeof(FRow)},{TEXT("StoreFixed"),sizeof(FStorage),alignof(FStorage),sizeof(FStorage)},{TEXT("Controller:Row"),sizeof(R),alignof(R),sizeof(R)},{TEXT("Controller:Header"),sizeof(H),alignof(H),sizeof(H)},{TEXT("Controller:Snapshot"),sizeof(S),alignof(S),sizeof(S)},{TEXT("PrivateStatsGroup"),sizeof(FStatsGroup),alignof(FStatsGroup),sizeof(FStatsGroup)},{TEXT("PublicStatsGroup"),sizeof(FVaRestInspectorHttpStats),alignof(FVaRestInspectorHttpStats),sizeof(FVaRestInspectorHttpStats)}};
 for (uint32 N=0;N<UE_ARRAY_COUNT(Rows) && N<Capacity;++N) Out[N]=Rows[N]; return UE_ARRAY_COUNT(Rows);
}
void FStore::RecordCumulativeDiagnostics() const
{
 if (!ProductionDomain) return;
 // Checkpoint of per-capture diagnostics, never an admission meter. Clear may reset its semantic counters.
 auto Add=[](uint64& C,uint64 Delta) { C=Delta>MAX_uint64-C?MAX_uint64:C+Delta; };
 { const uint64 Current=State.DroppedEvents; const uint64 Delta=Current>=CumulativeCheckpoint.DroppedEvents?Current-CumulativeCheckpoint.DroppedEvents:Current; Add(ProductionDomain->Identity.CumulativeRefusals.DroppedEvents,Delta); CumulativeCheckpoint.DroppedEvents=Current; }
 { const uint64 Current=State.DroppedBytes; const uint64 Delta=Current>=CumulativeCheckpoint.DroppedBytes?Current-CumulativeCheckpoint.DroppedBytes:Current; Add(ProductionDomain->Identity.CumulativeRefusals.DroppedBytes,Delta); CumulativeCheckpoint.DroppedBytes=Current; }
 { const uint64 Current=State.RefusedRows; const uint64 Delta=Current>=CumulativeCheckpoint.RefusedRows?Current-CumulativeCheckpoint.RefusedRows:Current; Add(ProductionDomain->Identity.CumulativeRefusals.RefusedRows,Delta); CumulativeCheckpoint.RefusedRows=Current; }
 { const uint64 Current=State.MetadataOmitted; const uint64 Delta=Current>=CumulativeCheckpoint.MetadataOmitted?Current-CumulativeCheckpoint.MetadataOmitted:Current; Add(ProductionDomain->Identity.CumulativeRefusals.MetadataOmitted,Delta); CumulativeCheckpoint.MetadataOmitted=Current; }
 { const uint64 Current=State.UnsupportedAllocator; const uint64 Delta=Current>=CumulativeCheckpoint.UnsupportedAllocator?Current-CumulativeCheckpoint.UnsupportedAllocator:Current; Add(ProductionDomain->Identity.CumulativeRefusals.UnsupportedAllocator,Delta); CumulativeCheckpoint.UnsupportedAllocator=Current; }
 { const uint64 Current=State.InterruptedRows; const uint64 Delta=Current>=CumulativeCheckpoint.InterruptedRows?Current-CumulativeCheckpoint.InterruptedRows:Current; Add(ProductionDomain->Identity.CumulativeRefusals.InterruptedRows,Delta); CumulativeCheckpoint.InterruptedRows=Current; }
 { const uint64 Current=State.AttachLosses; const uint64 Delta=Current>=CumulativeCheckpoint.AttachLosses?Current-CumulativeCheckpoint.AttachLosses:Current; Add(ProductionDomain->Identity.CumulativeRefusals.AttachLosses,Delta); CumulativeCheckpoint.AttachLosses=Current; }
 { const uint64 Current=State.OmittedClients; const uint64 Delta=Current>=CumulativeCheckpoint.OmittedClients?Current-CumulativeCheckpoint.OmittedClients:Current; Add(ProductionDomain->Identity.CumulativeRefusals.OmittedClients,Delta); CumulativeCheckpoint.OmittedClients=Current; }
 { const uint64 Current=State.ContractViolations; const uint64 Delta=Current>=CumulativeCheckpoint.ContractViolations?Current-CumulativeCheckpoint.ContractViolations:Current; Add(ProductionDomain->Identity.CumulativeRefusals.ContractViolations,Delta); CumulativeCheckpoint.ContractViolations=Current; }
 { const uint64 Current=State.OmittedStatsGroups; const uint64 Delta=Current>=CumulativeCheckpoint.OmittedStatsGroups?Current-CumulativeCheckpoint.OmittedStatsGroups:Current; Add(ProductionDomain->Identity.CumulativeRefusals.OmittedStatsGroups,Delta); CumulativeCheckpoint.OmittedStatsGroups=Current; }
 { const uint64 Current=State.OmittedLinks; const uint64 Delta=Current>=CumulativeCheckpoint.OmittedLinks?Current-CumulativeCheckpoint.OmittedLinks:Current; Add(ProductionDomain->Identity.CumulativeRefusals.OmittedLinks,Delta); CumulativeCheckpoint.OmittedLinks=Current; }
 { const uint64 Current=State.OmittedMarkers; const uint64 Delta=Current>=CumulativeCheckpoint.OmittedMarkers?Current-CumulativeCheckpoint.OmittedMarkers:Current; Add(ProductionDomain->Identity.CumulativeRefusals.OmittedMarkers,Delta); CumulativeCheckpoint.OmittedMarkers=Current; }
 { const uint64 Current=State.OmittedScopes; const uint64 Delta=Current>=CumulativeCheckpoint.OmittedScopes?Current-CumulativeCheckpoint.OmittedScopes:Current; Add(ProductionDomain->Identity.CumulativeRefusals.OmittedScopes,Delta); CumulativeCheckpoint.OmittedScopes=Current; }
 { const uint64 Current=State.ExcerptsSkipped; const uint64 Delta=Current>=CumulativeCheckpoint.ExcerptsSkipped?Current-CumulativeCheckpoint.ExcerptsSkipped:Current; Add(ProductionDomain->Identity.CumulativeRefusals.ExcerptsSkipped,Delta); CumulativeCheckpoint.ExcerptsSkipped=Current; }
 if (State.bLossCountersSaturated || ProductionDomain->Pending.LossEpoch.load()==MAX_uint64) ProductionDomain->LossSaturated.store(true,std::memory_order_release);
}
#include "VaRestInspectorSocketStore.inl"
} // namespace VaRest::Inspector::Private
#endif
