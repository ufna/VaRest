// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestInspectorGraphQL.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Text/SMultiLineEditableText.h"
#include "Widgets/Views/SListView.h"

/** Bounded, read-only view. Keep only IDs in the virtual list. Resolve details on refresh. */
class SVaRestGraphQLView final : public SCompoundWidget
{
	using FItem = TSharedPtr<uint64>;
	TArray<FItem> Items;
	TSharedPtr<SListView<FItem>> List;
	TFunction<bool(const FVaRestGraphQLRow&)> Filter;
	FText Detail;
	uint64 Selected = 0, Revision = 0;
	double UpdateAt = 0;

	const FVaRestGraphQLRow* Get(uint64 Id) const
	{
		return FVaRestInspectorGraphQL::Get().Rows().FindByPredicate([Id](const auto& Row) { return Row.Id == Id; });
	}

	void Describe()
	{
		const auto* Row = Get(Selected);
		if (!Row)
		{
			Detail = FText::FromString(TEXT("Capture a GraphQL operation\n\nEnable capture, run a query in your game and select it here. Search by operation name, kind, transport or outcome."));
			return;
		}
		FString Text = FString::Printf(TEXT("%s   /   %s   /   %s\n%s    %d ms    %d events    %d reconnects    %d errors\n"),
			*Row->Kind, *Row->Name, *Row->Transport, *Row->State, Row->DurationMs, Row->Events, Row->Reconnects, Row->Errors);
		if (Row->Status) Text += FString::Printf(TEXT("HTTP %d\n"), Row->Status);
		if (!Row->Paths.IsEmpty()) Text += TEXT("\nError paths\n") + Row->Paths + TEXT("\n");
		if (!Row->History.IsEmpty()) Text += TEXT("\nRecent events\n") + FString::Join(Row->History, TEXT("\n")) + TEXT("\n");
		if (Row->Document.IsEmpty()) Text += TEXT("\nDocument and payload shapes unavailable.");
		else
		{
			Text += TEXT("\nDocument   /   strings and numbers hidden\n") + Row->Document;
			Text += TEXT("\n\nVariables\n") + Row->Variables;
			if (!Row->Result.IsEmpty()) Text += TEXT("\n\nLatest data\n") + Row->Result;
		}
		Detail = FText::FromString(MoveTemp(Text));
	}

	TSharedRef<ITableRow> MakeRow(FItem Id, const TSharedRef<STableViewBase>& Owner)
	{
		const auto* Row = Get(*Id);
		if (!Row) return SNew(STableRow<FItem>, Owner);
		const auto Color = Row->Errors || Row->State == TEXT("Error") ? FLinearColor(1.f,.46f,.28f)
			: Row->State == TEXT("Live") || Row->State == TEXT("OK") ? FLinearColor(.35f,.86f,.62f) : FLinearColor(1.f,.76f,.26f);
		return SNew(STableRow<FItem>, Owner).Padding(6)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(Row->Name))]
				+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).ColorAndOpacity(FLinearColor(.58f,.65f,.73f))
					.Text(FText::FromString(Row->Kind + TEXT("   /   ") + Row->Transport))]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).ColorAndOpacity(Color).Text(FText::FromString(Row->State))]
				+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(Row->Events ?
					FString::Printf(TEXT("%d events"), Row->Events) : FString::Printf(TEXT("%d ms"), Row->DurationMs)))]
			]
		];
	}
public:
	SLATE_BEGIN_ARGS(SVaRestGraphQLView) {}
		SLATE_ARGUMENT(TFunction<bool(const FVaRestGraphQLRow&)>, Filter)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		Filter = Args._Filter;
		ChildSlot
		[
			SNew(SSplitter)
			+ SSplitter::Slot().Value(.38f)
			[SAssignNew(List, SListView<FItem>).ListItemsSource(&Items).SelectionMode(ESelectionMode::Single)
				.OnGenerateRow(this, &SVaRestGraphQLView::MakeRow)
				.OnSelectionChanged_Lambda([this](FItem Id, ESelectInfo::Type) { if (Id) { Selected = *Id; Describe(); } })]
			+ SSplitter::Slot().Value(.62f)
			[SNew(SScrollBox) + SScrollBox::Slot().Padding(12)
				[SNew(SMultiLineEditableText).IsReadOnly(true).AutoWrapText(true).Text_Lambda([this] { return Detail; })]]
		];
		Describe();
	}

	void Tick(const FGeometry&, double Now, float) override
	{
		if (Now < UpdateAt) return;
		UpdateAt = Now + .2;
		const auto& History = FVaRestInspectorGraphQL::Get();
		const auto& Rows = History.Rows();
		TArray<uint64> Visible;
		for (int I = Rows.Num() - 1; I >= 0; --I) if (Filter(Rows[I])) Visible.Add(Rows[I].Id);
		if (Revision == History.Revision() && Visible.Num() == Items.Num())
		{
			bool Same = true;
			for (int I = 0; I < Visible.Num(); ++I) Same &= Visible[I] == *Items[I];
			if (Same) return;
		}
		Revision = History.Revision();
		if (!Visible.Contains(Selected)) Selected = Visible.IsEmpty() ? 0 : Visible[0];
		Items.Reset();
		for (uint64 Id : Visible) Items.Add(MakeShared<uint64>(Id));
		List->RequestListRefresh();
		for (auto& Item : Items) if (*Item == Selected) List->SetSelection(Item, ESelectInfo::Direct);
		Describe();
	}
};
