// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
// GTK presentation only. Borrowed frame/attempt readers never escape this call.
int64 FVaRestInspectorFrameRowModel::PresentationBytes() const
{
 int64 Bytes=sizeof(*this)+128;
 for (const auto* Value:{&Channel,&Route,&MessageId,&Protocol,&Searchable}) Bytes+=Value->GetAllocatedSize();
 for (const auto& Value:Columns) Bytes+=int64(Value.ToString().Len()+1)*sizeof(TCHAR);
 return Bytes;
}
bool FVaRestInspectorViewModel::MatchesFrame(const FVaRestInspectorFrameRowModel& F) const
{
 if (!F.bSynthetic && F.Id==RevealedFrame) return true;
 if (!F.bSynthetic && bHideControl && F.MessageKind==EVaRestTraceSocketMessageKind::Control) return false;
 for (FString Term:FrameTerms)
 {
  const bool Not=Term.RemoveFromStart(TEXT("-")); FString Key,Value; bool Match=false;
  if (!Term.Split(TEXT(":"),&Key,&Value)) Match=F.Searchable.Contains(Term);
  else
  {
   Key.ToLowerInline();
   if (Key==TEXT("route")) Match=F.Route.Contains(Value);
   else if (Key==TEXT("ns") || Key==TEXT("namespace") || Key==TEXT("channel")) Match=F.Channel.Contains(Value);
   else if (Key==TEXT("id") || Key==TEXT("msgid")) Match=F.MessageId.Equals(Value,ESearchCase::CaseSensitive) || LexToString(F.Id)==Value;
   else if (Key==TEXT("dir")) Match=!F.bSynthetic && ((Value.Equals(TEXT("in"),ESearchCase::IgnoreCase) && F.Direction==EVaRestTraceSocketDirection::In) || (Value.Equals(TEXT("out"),ESearchCase::IgnoreCase) && F.Direction==EVaRestTraceSocketDirection::Out));
   else if (Key==TEXT("kind")) Match=F.bSynthetic ? F.Columns[3].ToString().Contains(Value) : Value.Equals(TEXT("binary"),ESearchCase::IgnoreCase) ? F.FrameKind==EVaRestTraceSocketFrameKind::Binary : Value.Equals(TEXT("text"),ESearchCase::IgnoreCase) ? F.FrameKind==EVaRestTraceSocketFrameKind::Text : F.Columns[3].ToString().Contains(Value);
   else if (Key==TEXT("is")) Match=Value.Equals(TEXT("control"),ESearchCase::IgnoreCase) ? F.MessageKind==EVaRestTraceSocketMessageKind::Control : Value.Equals(TEXT("autopong"),ESearchCase::IgnoreCase) && F.bAutoPong;
   else Match=F.Searchable.Contains(Term);
  }
  if (Match==Not) return false;
 }
 return true;
}
void FVaRestInspectorViewModel::ReadSocketDetails(const FVaRestInspectorRecordView& Row)
{
 Detail={}; Detail.bSocket=true; Detail.Id=LexToString(Row.RequestId); Detail.Url=Copy(Row.Started.Text(EText::Url),8192);
 Detail.ScriptObject=Text(Row.Started,EText::ScriptObject); Detail.ScriptFunction=Text(Row.Started,EText::ScriptFunction); Detail.SourceFile=Text(Row.Started,EText::SourceFile);
 Detail.ScriptCodeOffset=Row.Started.Fixed ? Row.Started.Fixed->Scalars.ScriptCodeOffset : INDEX_NONE; Detail.SourceLine=Row.Started.Fixed ? Row.Started.Fixed->Scalars.SourceLine : 0;
 const bool Sio=Row.SocketProtocol==TEXT("sio") || Row.SocketProtocol==TEXT("SocketIO");
 TMap<uint64,uint64> Numbers;
 uint64 Ordinal=Row.SocketAttemptsOmitted;
 Row.ForEachSocketAttempt([&](const FVaRestInspectorSocketAttemptView& A) { Numbers.Add(A.AttemptId,++Ordinal); });
 const auto TimeLabel=[&](double Clock)
 {
  return Row.bStartedAtKnown && Clock>=Row.StartedAt ? FString::Printf(TEXT("%.3f"),Clock-Row.StartedAt) : FString(TEXT("—"));
 };
 Detail.bPeer=Row.SocketProtocol==TEXT("WebRTC");
 Detail.bNativeSocket=VaRest::Inspector::IsNativeSocket(Row.SocketProtocol);
 if (Detail.bNativeSocket)
 {
  AttemptOptions.Reset();
  FString Info=FString::Printf(TEXT("%s %s #%llu    /    %s    /    %s%s\nReceived %llu    /    Queued %llu    /    Dropped %llu\nPayload bytes    %llu down    /    %llu queued\n"),
   VaRest::Inspector::SocketLabel(Row.SocketProtocol),*Row.SocketName.ToString(),Row.RequestId,*Row.SocketState.ToString(),*Row.SocketEntry.ToString(),
   Row.bPartial ? TEXT("    /    partial capture") : TEXT(""),Row.SocketFramesIn,Row.SocketFramesOut,Row.SocketDroppedFrames,Row.WireBytesDown,Row.WireBytesUp);
  if (Row.SocketEntry==TEXT("Raw")) Info+=TEXT("TCP reads can split or combine writes.\n");
  Info+=TEXT("Outbound counts reflect queue admission. Addresses and payloads are private.");
  Detail.Overview=FText::FromString(Info);
  Info+=FString::Printf(TEXT("\nScope %llu    /    %d messages retained    /    %llu evicted\n"),Row.ScopeId,Row.SocketFramesRetained,Row.SocketFramesEvicted);
  Row.ForEachSocketAttempt([&](const FVaRestInspectorSocketAttemptView& A)
  {
   Info+=FString::Printf(TEXT("\nAttempt %llu"),A.AttemptId);
   if (A.Opened.Fixed) Info+=FString::Printf(TEXT("    /    Ready in %.2f ms"),A.Opened.Fixed->Scalars.SocketConnectMs);
   if (A.Closed.Fixed)
   {
    Info+=TEXT("    /    ")+Text(A.Closed,EText::SocketCloseReason);
    const auto& Close=A.Closed.Fixed->Scalars;
    if (Close.bSocketReconnect) Info+=FString::Printf(TEXT("    /    Retry in %.2f s"),Close.Delay);
   }
  });
  Detail.Connection=FText::FromString(MoveTemp(Info));
 }
 else if (Detail.bPeer)
 {
  AttemptOptions.Reset();
  FString State=Row.bSocketReleased ? TEXT("Closed") : Row.SocketState.ToString();
  FString Info=FString::Printf(TEXT("WebRTC peer #%llu    /    %s%s\nDataChannel  varest    /    ID 0    /    Reliable, ordered binary\n"),
   Row.RequestId,*State,Row.bPartial ? TEXT("    /    partial capture") : TEXT(""));
  FString Close;
  Row.ForEachSocketAttempt([&](const FVaRestInspectorSocketAttemptView& A)
  {
   if (A.Opened.Fixed)
    Info+=FString::Printf(TEXT("%s    /    Channel opened in %.1f ms\n"),*Text(A.Opened,EText::SocketProtocol),A.Opened.Fixed->Scalars.SocketConnectMs);
   if (A.Closed.Fixed) Close=Text(A.Closed,EText::SocketCloseReason);
  });
  FString Path, Events; uint64 LastRoute=0;
  for (const auto& Note:Row.Notes) if (Note.Fixed)
  {
   const auto& S=Note.Fixed->Scalars;
   const FString Message=Text(Note,EText::SocketMessage);
   if (S.SocketNoteKind==EVaRestTraceSocketNoteKind::SendDropped) Events+=TEXT("Send rejected    /    ")+Message+TEXT("\n");
   else if (S.SocketNoteKind==EVaRestTraceSocketNoteKind::Peer)
   {
    if (Message.StartsWith(TEXT("ICE ")))
    {
     if (Note.Fixed->Header.Seq>=LastRoute) { LastRoute=Note.Fixed->Header.Seq; Path=Message; }
    }
    else Events+=Message+TEXT("\n");
   }
  }
  if (!Path.IsEmpty()) Info+=Path;
  if (Row.SocketRtt>=0) Info+=FString::Printf(TEXT("    /    RTT %.2f ms"),Row.SocketRtt*1000);
  Info+=FString::Printf(TEXT("\nSent: %llu    /    Received: %llu    /    Rejected: %llu\nPayload bytes: %llu up    /    %llu down\n"),
   Row.SocketFramesOut,Row.SocketFramesIn,Row.SocketDroppedFrames,Row.WireBytesUp,Row.WireBytesDown);
  if (!Close.IsEmpty()) Info+=Close+TEXT("\n");
  Detail.Overview=FText::FromString(Info);
  Detail.Connection=FText::FromString(Info+TEXT("\nSignaling and send events\n")+Events+FString::Printf(TEXT("\nScope %llu    /    %s\n%d messages retained    /    %llu evicted    /    %llu omitted"),
   Row.ScopeId,*Copy(Row.ScopeLabel),Row.SocketFramesRetained,Row.SocketFramesEvicted,Row.SocketFramesOmitted));
 }
 else
 {
  Detail.Overview=FText::FromString(FString::Printf(TEXT("Socket #%llu / %s / %s%s\n%s\nScope %llu: %s\nName: %s / Entry: %s\nReady: %s / Released: %s / Partial capture: %s\n%llu observed attempts (%llu older details omitted)\nFrames: %llu in / %llu out / %d retained / %llu evicted / %llu omitted\nBytes: %llu up / %llu down\n%llu dropped frames / late excerpts: %llu evicted / %llu unknown"),Row.RequestId,*Row.SocketProtocol.ToString(),*Row.SocketState.ToString(),Row.SocketCloseCode ? *FString::Printf(TEXT(" %d"),Row.SocketCloseCode) : TEXT(""),*Detail.Url,Row.ScopeId,*Copy(Row.ScopeLabel),*Row.SocketName.ToString(),*Row.SocketEntry.ToString(),Row.bSocketReady ? TEXT("yes") : TEXT("no"),Row.bSocketReleased ? TEXT("yes") : TEXT("no"),Row.bPartial ? TEXT("yes") : TEXT("no"),Row.ObservedDispatches,Row.SocketAttemptsOmitted,Row.SocketFramesIn,Row.SocketFramesOut,Row.SocketFramesRetained,Row.SocketFramesEvicted,Row.SocketFramesOmitted,Row.WireBytesUp,Row.WireBytesDown,Row.SocketDroppedFrames,Row.SocketLateExcerptsEvicted,Row.SocketLateExcerptsUnknown));
  const FString Origin = InitiatorLabel(Detail.ScriptObject, Detail.ScriptFunction, Detail.SourceFile, Detail.SourceLine);
  if (!Origin.IsEmpty()) Detail.Overview = FText::FromString(Detail.Overview.ToString() + TEXT("\nInitiator: ") + Origin);
  FString Connection=Detail.Overview.ToString()+FString::Printf(TEXT("\n\nFlow: %s / backpressure %s / pending %lld bytes\nRTT: %s\nFailure: %s\nObserved closed connection time: %s (open/uncaptured intervals are excluded)\n"),Row.bSocketReadPaused ? TEXT("read paused") : TEXT("read enabled"),Row.bSocketBackpressure ? TEXT("high") : TEXT("normal"),Row.SocketPendingBytes,Row.SocketRtt>=0 ? *FString::Printf(TEXT("%.3f ms"),Row.SocketRtt*1000) : TEXT("unknown"),*Row.SocketFailure.ToString(),Row.Total.bKnown ? *FString::Printf(TEXT("%.3f ms"),Row.Total.Seconds*1000) : TEXT("unknown"));
  TArray<TSharedPtr<FVaRestInspectorAttemptOption>> Options;
  auto AddAttempt=[&](uint64 Id,FString Label)
  {
   TSharedPtr<FVaRestInspectorAttemptOption> Item; for (const auto& Old:AttemptOptions) if (Old->Id==Id) { Item=Old; break; }
   if (!Item) Item=MakeShared<FVaRestInspectorAttemptOption>(); Item->Id=Id; Item->Label=FText::FromString(MoveTemp(Label)); Options.Add(MoveTemp(Item));
  };
  AddAttempt(0,TEXT("Latest retained connection attempt"));
  FString SelectedAttempt; uint64 Last=0; bool SelectionFound=false;
  Row.ForEachSocketAttempt([&](const FVaRestInspectorSocketAttemptView& A)
  {
   Last=A.AttemptId; AddAttempt(A.AttemptId,FString::Printf(TEXT("Connection attempt %llu%s"),Numbers.FindRef(A.AttemptId),A.bPartial ? TEXT(" / partial") : TEXT("")));
   FString Part=FString::Printf(TEXT("\nConnection attempt %llu%s\n"),Numbers.FindRef(A.AttemptId),A.bPartial ? TEXT(" (partial)") : TEXT(""));
   if (A.Connecting.Fixed)
   {
    const auto& S=A.Connecting.Fixed->Scalars; Part+=Text(A.Connecting,EText::Url)+TEXT("\nHandshake headers\n")+Headers(A.Connecting)+TEXT("Offered protocols: ");
    for (const auto& P:A.Connecting.Pairs(A.Connecting.Fixed->Protocols)) Part+=Copy(A.Connecting.Read(P.First),128)+TEXT(" ");
    Part+=FString::Printf(TEXT("\nGap: %.3f ms / kind %d\n"),S.GapSeconds*1000,static_cast<int32>(S.SocketGap));
   }
   if (A.Opened.Fixed) Part+=FString::Printf(TEXT("Open: connect %.3f ms / selected protocol %s\n"),A.Opened.Fixed->Scalars.SocketConnectMs,*Text(A.Opened,EText::SocketProtocol));
   if (A.Closed.Fixed)
   {
    const auto& S=A.Closed.Fixed->Scalars;
    const TCHAR* By[]={TEXT("client"),TEXT("server"),TEXT("transport"),TEXT("heartbeat"),TEXT("timeout")}; const int32 Index=static_cast<int32>(S.SocketCloseBy);
    Part+=FString::Printf(TEXT("Close %d by %s / clean %s / HTTP status %d\nReason: %s\nFailure: %s / error kind %d\nReconnect: %s in %.3f s / gave up %s / while read paused %s\n"),S.SocketCloseCode,Index<UE_ARRAY_COUNT(By) ? By[Index] : TEXT("unknown"),S.bSocketClean ? TEXT("yes") : TEXT("no"),S.Status,*Text(A.Closed,EText::SocketCloseReason),*S.FailureDetail.ToString(),static_cast<int32>(S.ErrorKind),S.bSocketReconnect ? TEXT("yes") : TEXT("no"),S.Delay,S.bSocketGaveUp ? TEXT("yes") : TEXT("no"),S.bSocketReadPaused ? TEXT("yes") : TEXT("no"));
   }
   if (!SelectedDispatch || SelectedDispatch==A.AttemptId) { SelectedAttempt=Part; SelectionFound=SelectedDispatch==A.AttemptId; }
   if (Connection.Len()<100000) Connection+=Part;
  });
  AttemptOptions=MoveTemp(Options); Detail.AttemptLabel=FText::FromString(SelectedDispatch && !SelectionFound ? TEXT("Selected connection attempt was evicted") : Last ? FString::Printf(TEXT("Attempt %llu of %llu"),Numbers.FindRef(SelectedDispatch ? SelectedDispatch : Last),Ordinal) : TEXT("No retained connection attempts"));
  if (SelectedDispatch && SelectionFound) Connection+=TEXT("\nSelected attempt\n")+SelectedAttempt;
  Connection+=FString::Printf(TEXT("\nChannels / %d retained / %llu older states omitted\nNamespace\tState\tPublic id\tRecovered\tLast reason\n"),Row.SocketChannelsRetained,Row.SocketChannelsOmitted);
  Row.ForEachSocketChannel([&](const FVaRestInspectorPacketView& P)
  {
   if (!P.Fixed || Connection.Len()>100000) return;
   const auto& S=P.Fixed->Scalars;
   const TCHAR* State=S.SocketChannelState==EVaRestTraceSocketChannelState::Up ? TEXT("Up") : S.SocketChannelState==EVaRestTraceSocketChannelState::Refused ? TEXT("Refused") : TEXT("Down");
   Connection+=Text(P,EText::SocketChannel)+TEXT("\t")+State+TEXT("\t")+Text(P,EText::SocketPublicId)+(S.bSocketRecovered ? TEXT("\tyes\t") : TEXT("\tno\t"))+S.Reason.ToString()+TEXT(" ")+Text(P,EText::SocketMessage)+TEXT("\n");
  });
  Connection+=TEXT("\nRecent connection / request / namespace notes\n");
  const TCHAR* Notes[]={TEXT("Send dropped"),TEXT("Request / ack ended"),TEXT("Flow"),TEXT("Backpressure"),TEXT("Channel"),TEXT("Ping")};
  for (const auto& Note:Row.Notes) if (Note.Fixed)
  {
   const auto& S=Note.Fixed->Scalars; const int32 K=static_cast<int32>(S.SocketNoteKind);
   if (Connection.Len()>=120000) break;
   Connection+=FString::Printf(TEXT("%s / attempt %llu / "),K<UE_ARRAY_COUNT(Notes) ? Notes[K] : TEXT("Note"),Numbers.FindRef(S.SocketAttemptId))+Text(Note,EText::SocketChannel)+TEXT(" ")+Text(Note,EText::SocketRoute)+TEXT(" id=")+Text(Note,EText::SocketMsgId)
    +FString::Printf(TEXT(" / outcome %d / error %d / latency %.3f ms / count %lld / "),static_cast<int32>(S.SocketOutcome),static_cast<int32>(S.ErrorKind),S.SocketLatency*1000,S.SocketCount)+Text(Note,EText::SocketMessage)+TEXT("\n");
  }
  Detail.Connection=FText::FromString(Connection.Left(131072));
 }
 TSet<uint64> Seen; TArray<TSharedPtr<FVaRestInspectorFrameRowModel>> Next; int64 Bytes=0; int32 Hidden=0,Omitted=0; bool FrameFound=false;
 Row.ForEachSocketFrame([&](const FVaRestInspectorSocketFrameView& V)
 {
  if (!V.Metadata.Fixed) return; const auto& M=*V.Metadata.Fixed; const auto& S=M.Scalars;
  auto F=FrameCache.FindRef(V.FrameId); const bool bNew=!F; const uint64 ExcerptSeq=V.Excerpt.Fixed ? V.Excerpt.Fixed->Header.Seq : 0;
  if (!F || F->MetadataSeq!=M.Header.Seq || F->ExcerptSeq!=ExcerptSeq || F->ExcerptState!=V.ExcerptState || F->bMetadataOmitted!=M.Header.bMetadataOmitted)
  {
   if (!F) F=MakeShared<FVaRestInspectorFrameRowModel>(); F->Id=V.FrameId; F->AttemptId=V.AttemptId; F->MetadataSeq=M.Header.Seq; F->Clock=M.Header.Time; F->Direction=S.SocketDirection; F->FrameKind=S.SocketFrameKind; F->bAutoPong=S.bSocketAutoReplied; F->ExcerptSeq=ExcerptSeq; F->ExcerptState=V.ExcerptState; F->bMetadataOmitted=M.Header.bMetadataOmitted;
   F->Channel=Copy(V.Metadata.Text(EText::SocketChannel),256); F->Route=Copy(V.Metadata.Text(EText::SocketRoute),256); F->MessageId=Copy(V.Metadata.Text(EText::SocketMsgId),1024); F->Protocol=S.SocketProtocolTag.IsNone() ? FString() : S.SocketProtocolTag.ToString(); F->MessageKind=S.SocketMessageKind;
   F->bLinkable=!M.Header.bMetadataOmitted && !F->MessageId.IsEmpty() && V.Metadata.Text(EText::SocketMsgId).Len()<=1024 && V.Metadata.Text(EText::SocketChannel).Len()<=256;
   for (TCHAR C:F->MessageId) if (C==0) F->bLinkable=false;
   for (TCHAR C:F->Channel) if (C==0) F->bLinkable=false;
   FString Attachments; for (int32 I=0;I<S.AttachmentCount;++I) Attachments+=FString::Printf(TEXT("%s%lld"),I ? TEXT(", ") : TEXT(""),S.AttachmentSizes[I]);
   const TCHAR* Kinds[]={TEXT("Message"),TEXT("Request"),TEXT("Reply"),TEXT("Error reply"),TEXT("Control")}; const int32 K=static_cast<int32>(S.SocketMessageKind);
   const TCHAR* Lanes[]={TEXT("Bypass"),TEXT("Ready"),TEXT("Backlog")}; const int32 L=static_cast<int32>(S.SocketLane);
   FString Values[]={LexToString(V.FrameId),S.SocketDirection==EVaRestTraceSocketDirection::In ? FString(TEXT("In")) : FString(TEXT("Out")),TimeLabel(M.Header.Time),S.SocketFrameKind==EVaRestTraceSocketFrameKind::Binary ? FString(TEXT("Binary")) : FString(TEXT("Text")),F->Channel,F->Route,F->MessageId,F->Protocol,LexToString(S.SocketBytes),M.Header.bMetadataOmitted ? FString(TEXT("unknown")) : FString(L<UE_ARRAY_COUNT(Lanes) ? Lanes[L] : TEXT("unknown")),Attachments};
   if (Detail.UsesMessageView()) { Values[9].Reset(); Values[10].Reset(); }
   if (F->bAutoPong) Values[7]+=TEXT(" / auto-pong");
   if (!Detail.UsesMessageView() && !M.Header.bMetadataOmitted) Values[3]+=TEXT(" / ")+FString(K<UE_ARRAY_COUNT(Kinds) ? Kinds[K] : TEXT("unknown"));
   for (int32 I=0;I<UE_ARRAY_COUNT(Values);++I) F->Columns[I]=FText::FromString(MoveTemp(Values[I]));
   F->Searchable=F->Channel+TEXT(" ")+F->Route+TEXT(" ")+F->MessageId+TEXT(" ")+F->Protocol+TEXT(" ")+F->Columns[1].ToString()+TEXT(" ")+F->Columns[3].ToString();
   F->CachedBytes=F->PresentationBytes();
  }
  if ((Sio && bHideEngineIo && F->Protocol.StartsWith(TEXT("eio:")) && F->Id!=RevealedFrame) || !MatchesFrame(*F)) { ++Hidden; return; }
  if (Seen.Num()>=5000 || F->CachedBytes>8*1024*1024-Bytes) { ++Omitted; return; }
  Bytes+=F->CachedBytes; Seen.Add(V.FrameId);
  if (bNew) FrameCache.Add(V.FrameId,F);
  if (V.FrameId==SelectedFrame)
  {
   FrameFound=true;
   if (V.ExcerptState==EVaRestInspectorDetailState::Present) Detail.FrameSource=BodySource(V.Excerpt);
   const TCHAR* States[]={TEXT("absent"),TEXT("pending"),TEXT("present"),TEXT("backlog"),TEXT("discarded"),TEXT("timed out"),TEXT("capture stopped"),TEXT("evicted"),TEXT("no producer"),TEXT("metadata omitted")}; const int32 St=static_cast<int32>(V.ExcerptState);
   const bool bDescriptor=S.SocketBytes>0 && S.SocketFrameKind==EVaRestTraceSocketFrameKind::Binary &&
    V.ExcerptState==EVaRestInspectorDetailState::Present && (!V.Excerpt.Fixed || !V.Excerpt.Fixed->Scalars.bBinaryCaptured);
   const TCHAR* Capture=bDescriptor ? TEXT("metadata only (binary capture off)") : St<UE_ARRAY_COUNT(States) ? States[St] : TEXT("unknown");
   if (Detail.bNativeSocket)
    Detail.FrameOverview=FText::FromString(FString::Printf(TEXT("%s #%llu    /    %s    /    %lld bytes\n%s    /    Attempt %llu    /    Metadata only"),
     VaRest::Inspector::SocketLabel(Row.SocketProtocol),V.FrameId,S.SocketDirection==EVaRestTraceSocketDirection::In ? TEXT("Received") : TEXT("Queued"),
     S.SocketBytes,*F->Channel,V.AttemptId));
   else if (Detail.bPeer)
    Detail.FrameOverview=FText::FromString(FString::Printf(TEXT("WebRTC message #%llu    /    %s    /    %lld bytes\nDataChannel  %s    /    Binary    /    Excerpt: %s"),
     V.FrameId,S.SocketDirection==EVaRestTraceSocketDirection::In ? TEXT("Received") : TEXT("Sent"),S.SocketBytes,*F->Channel,Capture));
   else
   {
    FString Info=FString::Printf(TEXT("Frame #%llu    /    %s    /    %lld bytes"),V.FrameId,
     S.SocketDirection==EVaRestTraceSocketDirection::In ? TEXT("Received") : TEXT("Sent"),S.SocketBytes);
    if (const auto* Number=Numbers.Find(V.AttemptId)) Info+=FString::Printf(TEXT("    /    Attempt %llu"),*Number);
    if (!F->Channel.IsEmpty()) Info+=TEXT("\nChannel    ")+F->Channel;
    if (!F->Route.IsEmpty()) Info+=TEXT("    /    Route    ")+F->Route;
    if (!F->MessageId.IsEmpty()) Info+=TEXT("    /    ID    ")+F->MessageId;
    if (!F->Protocol.IsEmpty()) Info+=TEXT("\nProtocol    ")+F->Protocol;
    Info+=TEXT("\nExcerpt    ")+FString(Capture);
    if (M.Header.bMetadataOmitted) Info+=TEXT("    /    partial metadata");
    if (S.bSocketAutoReplied) Info+=TEXT("\nAutomatic reply");
    if (!F->Columns[9].IsEmpty()) Info+=TEXT("\nLane    ")+F->Columns[9].ToString();
    if (S.SocketReceivedAt>=Row.StartedAt && Row.bStartedAtKnown) Info+=TEXT("    /    Received    ")+TimeLabel(S.SocketReceivedAt)+TEXT(" s");
    if (S.SocketCalledAt>=Row.StartedAt && Row.bStartedAtKnown) Info+=TEXT("    /    Called    ")+TimeLabel(S.SocketCalledAt)+TEXT(" s");
    if (!F->Columns[10].IsEmpty()) Info+=TEXT("\nAttachments    ")+F->Columns[10].ToString();
    Detail.FrameOverview=FText::FromString(MoveTemp(Info));
   }
  }
  Next.Add(F);
 },true);
 const int32 MessagesShown=Next.Num();
 for (auto It=FrameCache.CreateIterator();It;++It) if (!Seen.Contains(It.Key())) It.RemoveCurrent();
 const auto Marker=[&](const FVaRestInspectorPacketView& P,FString MarkerKind,FString Description)
 {
  if (!P.Fixed || Next.Num()>=5200) return;
  TSharedPtr<FVaRestInspectorFrameRowModel> F;
  for (const auto& Old:FrameRows) if (Old->bSynthetic && Old->MetadataSeq==P.Fixed->Header.Seq && Old->AttemptId==P.Fixed->Scalars.SocketAttemptId && Old->Columns[3].ToString()==MarkerKind) { F=Old; break; }
  if (!F) F=MakeShared<FVaRestInspectorFrameRowModel>(); F->bSynthetic=true; F->Clock=P.Fixed->Header.bSnapshot ? -1 : P.Fixed->Header.Time; F->MetadataSeq=P.Fixed->Header.Seq;
  F->AttemptId=P.Fixed->Scalars.SocketAttemptId; F->Channel=Text(P,EText::SocketChannel); F->Route=Text(P,EText::SocketRoute); F->MessageId=Text(P,EText::SocketMsgId);
  F->Columns[0]=FText::FromString(TEXT("—")); F->Columns[2]=FText::FromString(TimeLabel(F->Clock)); F->Columns[3]=FText::FromString(MarkerKind);
  F->Columns[4]=FText::FromString(F->Channel); F->Columns[5]=FText::FromString(F->Route); F->Columns[6]=FText::FromString(F->MessageId); F->Columns[7]=FText::FromString(Description.Left(256));
  F->MarkerDescription=FText::FromString(MoveTemp(Description)); F->Searchable=MarkerKind+TEXT(" ")+F->MarkerDescription.ToString()+TEXT(" ")+F->Channel+TEXT(" ")+F->Route+TEXT(" ")+F->MessageId;
  if (MatchesFrame(*F)) Next.Add(MoveTemp(F));
 };
 Row.ForEachSocketAttempt([&](const FVaRestInspectorSocketAttemptView& A)
 {
  if (Detail.bNativeSocket)
  {
   if (A.bHasConnecting) Marker(A.Connecting,TEXT("Attempt"),FString::Printf(TEXT("Attempt %llu"),A.AttemptId));
   if (A.bHasOpened) Marker(A.Opened,TEXT("Ready"),Row.SocketName.ToString());
   if (A.bHasClosed) Marker(A.Closed,TEXT("Close"),Text(A.Closed,EText::SocketCloseReason));
   return;
  }
  if (Detail.bPeer)
  {
   if (A.bHasConnecting) Marker(A.Connecting,TEXT("Created"),TEXT("WebRTC peer created"));
   if (A.bHasOpened) Marker(A.Opened,TEXT("Open"),TEXT("DataChannel opened"));
   if (A.bHasClosed) Marker(A.Closed,TEXT("Close"),Text(A.Closed,EText::SocketCloseReason));
   return;
  }
  if (A.bHasConnecting) Marker(A.Connecting,TEXT("Attempt"),FString::Printf(TEXT("Connection attempt %llu started%s"),Numbers.FindRef(A.AttemptId),A.bPartial ? TEXT(" (partial)") : TEXT("")));
  if (A.bHasOpened) Marker(A.Opened,TEXT("Open"),FString::Printf(TEXT("Connection attempt %llu opened"),Numbers.FindRef(A.AttemptId)));
  if (A.bHasClosed && A.Closed.Fixed) Marker(A.Closed,TEXT("Close"),FString::Printf(TEXT("Attempt %llu closed %d / "),Numbers.FindRef(A.AttemptId),A.Closed.Fixed->Scalars.SocketCloseCode)+Text(A.Closed,EText::SocketCloseReason));
 });
 for (const auto& P:Row.Notes) if (P.Fixed)
 {
  const auto& S=P.Fixed->Scalars;
  if (Detail.bNativeSocket && (S.SocketNoteKind==EVaRestTraceSocketNoteKind::ReceiveDropped || S.SocketNoteKind==EVaRestTraceSocketNoteKind::SendDropped))
   Marker(P,TEXT("Dropped"),FString::Printf(TEXT("%s %lld / "),S.SocketNoteKind==EVaRestTraceSocketNoteKind::ReceiveDropped ? TEXT("In") : TEXT("Out"),S.SocketCount)+Text(P,EText::SocketMessage));
  else if (Detail.bPeer && S.SocketNoteKind==EVaRestTraceSocketNoteKind::SendDropped)
   Marker(P,TEXT("Rejected"),Text(P,EText::SocketMessage));
  else if (S.SocketNoteKind==EVaRestTraceSocketNoteKind::SendDropped)
  {
   const TCHAR* Reasons[]={TEXT("volatile / not ready"),TEXT("queue overflow"),TEXT("rejected"),TEXT("stale pin"),TEXT("send limit")}; const int32 Reason=static_cast<int32>(S.SocketDropReason);
   Marker(P,TEXT("Dropped"),FString::Printf(TEXT("%lld sends dropped / %s"),S.SocketCount,Reason<UE_ARRAY_COUNT(Reasons) ? Reasons[Reason] : TEXT("unknown")));
  }
  else if (S.SocketNoteKind==EVaRestTraceSocketNoteKind::RequestEnded)
  {
   const TCHAR* Outcomes[]={TEXT("replied"),TEXT("error reply"),TEXT("timed out"),TEXT("connection ended"),TEXT("canceled")}; const int32 O=static_cast<int32>(S.SocketOutcome);
   Marker(P,Sio ? TEXT("ACK ended") : TEXT("Request ended"),Text(P,EText::SocketMsgId)+TEXT(" / ")+(O<UE_ARRAY_COUNT(Outcomes) ? Outcomes[O] : TEXT("unknown"))+FString::Printf(TEXT(" after %.3f ms"),S.SocketLatency*1000));
  }
 }
 Next.StableSort([](const auto& A,const auto& B) { return A->Clock==B->Clock ? A->MetadataSeq<B->MetadataSeq : A->Clock<B->Clock; });
 FrameRows=MoveTemp(Next);
 if (SelectedFrame && !FrameFound) Detail.FrameOverview=FText::FromString(TEXT("The selected message is outside the current view. Check filters and retention limits."));
 if (!SelectedFrame) Detail.FrameOverview=!SelectedMarker.IsEmpty() ? SelectedMarker : Detail.UsesMessageView() ? Detail.Overview : FText::FromString(TEXT("Select a frame to inspect its captured excerpt."));
 if (const auto F=FrameCache.FindRef(SelectedFrame); F && F->bLinkable)
 {
  double Best=TNumericLimits<double>::Max();
  Row.ForEachSocketFrame([&](const FVaRestInspectorSocketFrameView& V)
  {
   if (V.FrameId==F->Id || V.AttemptId!=F->AttemptId || !V.Metadata.Fixed || V.Metadata.Fixed->Header.bMetadataOmitted) return;
   const auto& Other=V.Metadata.Fixed->Scalars;
   if (Other.SocketDirection==F->Direction ||
       !V.Metadata.Text(EText::SocketChannel).Equals(FStringView(F->Channel),ESearchCase::CaseSensitive) ||
       !V.Metadata.Text(EText::SocketMsgId).Equals(FStringView(F->MessageId),ESearchCase::CaseSensitive)) return;
   const auto IsReply=[](auto Kind){return Kind==EVaRestTraceSocketMessageKind::Reply || Kind==EVaRestTraceSocketMessageKind::ErrorReply;};
   if ((IsReply(F->MessageKind) && Other.SocketMessageKind==EVaRestTraceSocketMessageKind::Request) ||
       (IsReply(Other.SocketMessageKind) && F->MessageKind==EVaRestTraceSocketMessageKind::Request))
   {
    const double Distance=FMath::Abs(V.Metadata.Fixed->Header.Time-F->Clock);
    if (Distance<Best || (Distance==Best && V.FrameId<Detail.LinkedFrameId)) { Best=Distance; Detail.LinkedFrameId=V.FrameId; }
   }
  });
 }
 if (const auto F=FrameCache.FindRef(SelectedFrame); F && F->bLinkable && ((F->Direction==EVaRestTraceSocketDirection::Out && F->MessageKind==EVaRestTraceSocketMessageKind::Request) || (F->Direction==EVaRestTraceSocketDirection::In && (F->MessageKind==EVaRestTraceSocketMessageKind::Reply || F->MessageKind==EVaRestTraceSocketMessageKind::ErrorReply))))
 {
  const FVaRestInspectorPacketView* End=nullptr;
  for (const auto& P:Row.Notes) if (P.Fixed && P.Fixed->Scalars.SocketNoteKind==EVaRestTraceSocketNoteKind::RequestEnded && P.Fixed->Scalars.SocketAttemptId==F->AttemptId && P.Text(EText::SocketChannel).Equals(FStringView(F->Channel),ESearchCase::CaseSensitive) && P.Text(EText::SocketMsgId).Equals(FStringView(F->MessageId),ESearchCase::CaseSensitive) && (!End || P.Fixed->Header.Seq>End->Fixed->Header.Seq)) End=&P;
  if (End)
  {
   const auto& S=End->Fixed->Scalars; const TCHAR* Outcomes[]={TEXT("replied"),TEXT("error reply"),TEXT("timed out"),TEXT("connection ended"),TEXT("canceled")}; const int32 Outcome=static_cast<int32>(S.SocketOutcome);
   const FString Duration=FMath::IsFinite(S.SocketLatency) && S.SocketLatency>=0 ? FString::Printf(TEXT("%.3f ms"),S.SocketLatency*1000) : FString(TEXT("unknown"));
   Detail.FrameOverview=FText::FromString(Detail.FrameOverview.ToString()+(Sio ? TEXT("\nACK: ") : TEXT("\nRequest: "))+(Outcome<UE_ARRAY_COUNT(Outcomes) ? Outcomes[Outcome] : TEXT("unknown"))+TEXT(" / latency ")+Duration);
  }
 }

 Detail.FrameStatus=FText::FromString(FString::Printf(TEXT("%d of %d messages / %d events / %d filtered / %d outside view / %llu evicted / %llu omitted"),MessagesShown,Row.SocketFramesRetained,FrameRows.Num()-MessagesShown,Hidden,Omitted,Row.SocketFramesEvicted,Row.SocketFramesOmitted));
}
