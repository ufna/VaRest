// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestInspectorModels.h"
#include "VaRestInspectorSettings.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Text/SMultiLineEditableText.h"
#include "Widgets/Views/SListView.h"

class SVaRestModelsView final : public SCompoundWidget
{
	using FItem = TSharedPtr<FString>;
	TArray<FItem> Items;
	TSharedPtr<SListView<FItem>> List;
	TFunction<bool(const FVaRestModelRow&)> Filter;
	FString Selected;
	FText Detail;
	uint64 Revision = 0;
	double UpdateAt = 0;
	bool bBodies = false;

	const FVaRestModelRow* Find(const FString& Id) const
	{
		return FVaRestInspectorModels::Get().Rows().FindByPredicate([&](const auto& Row)
		{
			return Row.Id == Id && Row.Owner.IsValid() && Filter(Row);
		});
	}

	void Describe()
	{
		const auto* Row = Find(Selected);
		if (!Row)
		{
			Detail = FText::FromString(TEXT("Capture a model update\n\nEnable capture and run a PsData binding with Inspect() in your game. Select a binding to compare its last update. Only explicitly shared numeric and boolean fields are shown."));
			return;
		}
		FString Text = FString::Printf(TEXT("%s   /   %s   /   %s\n%s   /   %s\n\n"),
			*Row->Label, *Row->Type, *Row->Source, *Row->Mode, *Row->State);
		if (bBodies)
		{
			Text += TEXT("Latest changes\n");
			if (!Row->Changes.Num()) Text += TEXT("No visible changes\n");
			for (auto M : Row->Changes.Members())
				Text += M.GetKey() + TEXT("    ") + M.Value[TEXT("before")].ToString() + TEXT("   →   ") + M.Value[TEXT("after")].ToString() + TEXT("\n");
			Text += TEXT("\nShared fields\n") + Row->Snapshot.ToString(EVaRestJsonFormat::Pretty);
		}
		else Text += TEXT("Enable body capture to see shared values on the next update.");
		Text += TEXT("\n\nWire schema\n");
		for (int32 I = 0; I < Row->Schema.Num(); ++I)
		{
			auto Field = Row->Schema.At(I);
			Text += Field[TEXT("key")].AsString() + TEXT("    ") + Field[TEXT("type")].AsString();
			if (Field[TEXT("event")].AsBool()) Text += TEXT("    Event");
			if (Field[TEXT("strict")].AsBool()) Text += TEXT("    Strict");
			Text += TEXT("\n");
		}
		Detail = FText::FromString(MoveTemp(Text));
	}

	TSharedRef<ITableRow> MakeRow(FItem Id, const TSharedRef<STableViewBase>& Owner)
	{
		const auto* Row = Find(*Id);
		if (!Row) return SNew(STableRow<FItem>, Owner);
		return SNew(STableRow<FItem>, Owner).Padding(7)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(Row->Label + TEXT("    ") + Row->Source))]
			+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock)
				.ColorAndOpacity(Row->State == TEXT("Applied") ? FLinearColor(.35f,.86f,.62f) : FLinearColor(1.f,.46f,.28f))
				.Text(FText::FromString(Row->Mode + TEXT("    ") + Row->State))]
		];
	}

public:
	SLATE_BEGIN_ARGS(SVaRestModelsView) {}
		SLATE_ARGUMENT(TFunction<bool(const FVaRestModelRow&)>, Filter)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		Filter = Args._Filter;
		ChildSlot
		[
			SNew(SSplitter)
			+ SSplitter::Slot().Value(.35f)
			[SAssignNew(List, SListView<FItem>).ListItemsSource(&Items).SelectionMode(ESelectionMode::Single)
				.OnGenerateRow(this, &SVaRestModelsView::MakeRow)
				.OnSelectionChanged_Lambda([this](FItem Id, ESelectInfo::Type) { if (Id) { Selected = *Id; Describe(); } })]
			+ SSplitter::Slot().Value(.65f)
			[SNew(SScrollBox) + SScrollBox::Slot().Padding(12)
				[SNew(SMultiLineEditableText).IsReadOnly(true).AutoWrapText(true).Text_Lambda([this] { return Detail; })]]
		];
		Describe();
	}

	void Tick(const FGeometry&, double Now, float) override
	{
		if (Now < UpdateAt) return;
		UpdateAt = Now + .2;
		const auto& History = FVaRestInspectorModels::Get();
		const auto& Rows = History.Rows();
		const bool bShow = GetDefault<UVaRestInspectorSettings>()->bCaptureBodies;
		TArray<FString> Visible;
		for (int32 I = Rows.Num() - 1; I >= 0; --I)
			if (Rows[I].Owner.IsValid() && Filter(Rows[I])) Visible.Add(Rows[I].Id);
		if (Revision == History.Revision() && bShow == bBodies && Items.Num() == Visible.Num())
		{
			bool bSame = true;
			for (int32 I = 0; I < Items.Num(); ++I) bSame &= *Items[I] == Visible[I];
			if (bSame) return;
		}
		Revision = History.Revision();
		bBodies = bShow;
		if (!Visible.Contains(Selected)) Selected = Visible.IsEmpty() ? FString{} : Visible[0];
		Items.Reset();
		for (const FString& Id : Visible) Items.Add(MakeShared<FString>(Id));
		List->RequestListRefresh();
		for (auto& Item : Items) if (*Item == Selected) List->SetSelection(Item, ESelectInfo::Direct);
		Describe();
	}
};
