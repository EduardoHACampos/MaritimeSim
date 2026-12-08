// MaritimeSim - scenario menu and objective panel (Slate, built in code: no widget assets needed).

#include "UI/ScenarioWidgets.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/SNullWidget.h"
#include "Styling/CoreStyle.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/RealWeather.h"

namespace
{
	const FLinearColor Panel(0.01f, 0.02f, 0.035f, 0.82f);
	const FLinearColor Accent(1.0f, 0.62f, 0.1f);
	const FLinearColor Soft(0.72f, 0.8f, 0.88f);
	const FLinearColor Done(0.35f, 0.9f, 0.45f);

	FSlateFontInfo Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}
}

// --- Menu ----------------------------------------------------------------------------------------------------------

void SScenarioMenu::Construct(const FArguments& InArgs)
{
	OnChosen = InArgs._OnChosen;
	OnHost = InArgs._OnHost;
	OnLeave = InArgs._OnLeave;
	OnJoin = InArgs._OnJoin;
	OnStation = InArgs._OnStation;
	OnClose = InArgs._OnClose;
	OnWeather = InArgs._OnWeather;
	OnWeatherMore = InArgs._OnWeatherMore;
	bCanPickScenario = InArgs._bCanPickScenario;

	auto SmallButton = [](const FString& Label, TFunction<void()> Clicked)
	{
		return SNew(SButton)
			.ButtonColorAndOpacity(FLinearColor(0.08f, 0.12f, 0.18f, 0.95f))
			.ContentPadding(FMargin(12.0f, 5.0f))
			.OnClicked_Lambda([Clicked]() { Clicked(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(FText::FromString(Label)).Font(Font(11, true)).ColorAndOpacity(FSlateColor(Soft))
			];
	};
	auto Heading = [](const FString& Label)
	{
		return SNew(STextBlock).Text(FText::FromString(Label)).Font(Font(12, true)).ColorAndOpacity(FSlateColor(FLinearColor::White));
	};

	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	auto AddEntry = [this, &List](EMaritimeScenario Scenario, int32 Number)
	{
		List->AddSlot().AutoHeight().Padding(0.0f, 4.0f)
		[
			SNew(SButton)
			.ButtonColorAndOpacity(FLinearColor(0.08f, 0.12f, 0.18f, 0.95f))
			.ContentPadding(FMargin(14.0f, 8.0f))
			.OnClicked_Lambda([this, Scenario]() { OnChosen.ExecuteIfBound(Scenario); return FReply::Handled(); })
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(Number > 0 ? FString::Printf(TEXT("%d   %s"), Number, *AScenarioDirector::GetTitle(Scenario)) : AScenarioDirector::GetTitle(Scenario)))
					.Font(Font(15, true))
					.ColorAndOpacity(Number > 0 ? FSlateColor(Accent) : FSlateColor(Soft))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(AScenarioDirector::GetDescription(Scenario)))
					.Font(Font(11))
					.ColorAndOpacity(FSlateColor(Soft))
					.AutoWrapText(true)
				]
			]
		];
	};
	if (bCanPickScenario)
	{
		int32 Number = 1;
		for (uint8 S = uint8(EMaritimeScenario::LaunchRecovery); S < uint8(EMaritimeScenario::Count); ++S)
		{
			AddEntry(static_cast<EMaritimeScenario>(S), Number++);
		}
		AddEntry(EMaritimeScenario::Free, 0);
	}
	else
	{
		List->AddSlot().AutoHeight().Padding(0.0f, 4.0f)
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("Scenarios are chosen by the host (they move everybody's ship and weather)."))).Font(Font(11)).ColorAndOpacity(FSlateColor(Soft))
		];
	}

	// Multiplayer row: Host / Join in single player; once in a session (hosting or connected) only a way back out
	// (Host there would drop everybody, Join another host would leave this one).
	TSharedRef<SWidget> SessionRow = SNullWidget::NullWidget;
	if (InArgs._bInSession)
	{
		SessionRow = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SmallButton(InArgs._LeaveText, [this]() { OnLeave.ExecuteIfBound(); })
			];
	}
	else
	{
		SessionRow = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SmallButton(TEXT("Host a session"), [this]() { OnHost.ExecuteIfBound(); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(18.0f, 0.0f, 6.0f, 0.0f).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("or join at"))).Font(Font(11)).ColorAndOpacity(FSlateColor(Soft))
			]
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
			[
				SAssignNew(AddressBox, SEditableTextBox)
				.HintText(FText::FromString(TEXT("host IP, e.g. 192.168.0.10")))
				.Font(Font(11))
				.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type How)
				{
					if (How == ETextCommit::OnEnter && !Text.IsEmpty())
					{
						OnJoin.ExecuteIfBound(Text.ToString());
					}
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
			[
				SmallButton(TEXT("Join"), [this]() { if (AddressBox.IsValid() && !AddressBox->GetText().IsEmpty()) { OnJoin.ExecuteIfBound(AddressBox->GetText().ToString()); } })
			];
	}

	ChildSlot
	.HAlign(HAlign_Center)
	.VAlign(VAlign_Center)
	[
		SNew(SBox)
		.WidthOverride(640.0f)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(Panel)
			.Padding(FMargin(22.0f, 18.0f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text(FText::FromString(TEXT("MaritimeSim"))).Font(Font(20, true)).ColorAndOpacity(FSlateColor(FLinearColor::White))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 10.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("O opens this menu again; Esc closes it. Scenarios start at the right spot with objectives and a timer (keys 1-6).")))
					.Font(Font(11)).ColorAndOpacity(FSlateColor(Soft)).AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					Heading(TEXT("Multiplayer   -   ") + InArgs._SessionText)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 5.0f, 0.0f, 10.0f)
				[
					SessionRow
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					Heading(TEXT("Crew station"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 5.0f, 0.0f, 10.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()[SmallButton(TEXT("Drive a vehicle (Tab)"), [this]() { OnStation.ExecuteIfBound(0); })]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f)[SmallButton(TEXT("Arm co-pilot"), [this]() { OnStation.ExecuteIfBound(1); })]
					+ SHorizontalBox::Slot().AutoWidth()[SmallButton(TEXT("LARS operator"), [this]() { OnStation.ExecuteIfBound(2); })]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					Heading(TEXT("Weather"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 5.0f, 0.0f, 10.0f).HAlign(HAlign_Left)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						bCanPickScenario && !InArgs._WeatherText.IsEmpty()
							? StaticCastSharedRef<SWidget>(SmallButton(InArgs._WeatherText, [this]() { OnWeather.ExecuteIfBound(); }))
							: StaticCastSharedRef<SWidget>(SNew(STextBlock).Text(FText::FromString(TEXT("set by the host"))).Font(Font(11, false)).ColorAndOpacity(FSlateColor(Soft)))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SmallButton(TEXT("Real weather, custom..."), [this]() { OnWeatherMore.ExecuteIfBound(); })
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					Heading(TEXT("Scenarios"))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					List
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(0.0f, 10.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(16.0f, 4.0f))
					.OnClicked_Lambda([this]() { OnClose.ExecuteIfBound(); return FReply::Handled(); })
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("Close"))).Font(Font(12, true))
					]
				]
			]
		]
	];
}

FReply SScenarioMenu::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	const FKey Key = InKeyEvent.GetKey();
	const bool bTyping = AddressBox.IsValid() && AddressBox->HasAnyUserFocusOrFocusedDescendants();
	if (Key == EKeys::Escape || (Key == EKeys::O && !bTyping))
	{
		OnClose.ExecuteIfBound();
		return FReply::Handled();
	}
	static const FKey Numbers[] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six };
	for (int32 i = 0; i < UE_ARRAY_COUNT(Numbers); ++i)
	{
		if (bCanPickScenario && !bTyping && Key == Numbers[i] && uint8(EMaritimeScenario::LaunchRecovery) + i < uint8(EMaritimeScenario::Count))
		{
			OnChosen.ExecuteIfBound(static_cast<EMaritimeScenario>(uint8(EMaritimeScenario::LaunchRecovery) + i));
			return FReply::Handled();
		}
	}
	return SCompoundWidget::OnKeyDown(MyGeometry, InKeyEvent);
}

// --- Objective panel -----------------------------------------------------------------------------------------------

void SScenarioPanel::Construct(const FArguments& InArgs)
{
	World = InArgs._World;

	ChildSlot
	.HAlign(HAlign_Right)
	.VAlign(VAlign_Top)
	.Padding(FMargin(0.0f, 12.0f, 12.0f, 0.0f))
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBox)
			.WidthOverride(470.0f)
			.Visibility(this, &SScenarioPanel::GetPanelVisibility)
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(Panel)
				.Padding(FMargin(14.0f, 10.0f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Text(this, &SScenarioPanel::GetHeader).Font(Font(14, true)).ColorAndOpacity(this, &SScenarioPanel::GetHeaderColor)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
					[
						SNew(STextBlock).Text(this, &SScenarioPanel::GetBody).Font(Font(11)).ColorAndOpacity(FSlateColor(Soft)).AutoWrapText(true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
					[
						SNew(STextBlock).Text(this, &SScenarioPanel::GetProgress).Font(Font(11, true)).ColorAndOpacity(FSlateColor(Accent))
					]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
		[
			SNew(STextBlock)
			.Visibility(this, &SScenarioPanel::GetHintVisibility)
			.Text(FText::FromString(TEXT("O  -  scenarios")))
			.Font(Font(11)).ColorAndOpacity(FSlateColor(Soft))
		]
	];
}

const AScenarioDirector* SScenarioPanel::Director() const
{
	return AScenarioDirector::Find(World.Get());
}

EVisibility SScenarioPanel::GetPanelVisibility() const
{
	const AScenarioDirector* D = Director();
	return D && D->GetScenario() != EMaritimeScenario::Free && D->GetObjectives().Num() > 0 ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
}

EVisibility SScenarioPanel::GetHintVisibility() const
{
	return GetPanelVisibility() == EVisibility::Collapsed ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
}

FSlateColor SScenarioPanel::GetHeaderColor() const
{
	const AScenarioDirector* D = Director();
	return FSlateColor(D && D->IsComplete() ? Done : FLinearColor::White);
}

FText SScenarioPanel::GetHeader() const
{
	const AScenarioDirector* D = Director();
	if (!D)
	{
		return FText::GetEmpty();
	}
	const int32 S = FMath::FloorToInt(D->GetElapsedSeconds());
	return FText::FromString(FString::Printf(TEXT("%s   %s   %d:%02d"), *AScenarioDirector::GetTitle(D->GetScenario()),
		D->IsComplete() ? TEXT("COMPLETE") : TEXT(""), S / 60, S % 60));
}

FText SScenarioPanel::GetBody() const
{
	const AScenarioDirector* D = Director();
	if (!D)
	{
		return FText::GetEmpty();
	}
	FString Body;
	const TArray<FScenarioObjective>& List = D->GetObjectives();
	for (int32 i = 0; i < List.Num(); ++i)
	{
		const TCHAR* Mark = List[i].bDone ? TEXT("[x]") : (i == D->GetCurrentObjective() ? TEXT("[>]") : TEXT("[  ]"));
		Body += FString::Printf(TEXT("%s %s%s"), Mark, *List[i].Text, i + 1 < List.Num() ? TEXT("\n") : TEXT(""));
	}
	return FText::FromString(Body);
}

FText SScenarioPanel::GetProgress() const
{
	const AScenarioDirector* D = Director();
	if (!D)
	{
		return FText::GetEmpty();
	}
	return FText::FromString(D->IsComplete() ? FString(TEXT("All objectives done. O = another scenario.")) : D->GetProgress());
}

// --- Weather panel ---------------------------------------------------------------------------------------------------

AOceanSurface* SWeatherPanel::Ocean() const
{
	if (UWorld* W = World.Get())
	{
		for (TActorIterator<AOceanSurface> It(W); It; ++It)
		{
			return *It;
		}
	}
	return nullptr;
}

FText SWeatherPanel::Value(int32 Field) const
{
	// The weather as it is now, whatever the mode: what the editor's steps start from.
	const AOceanSurface* O = Ocean();
	const UOceanSubsystem* Sub = World.IsValid() ? World->GetSubsystem<UOceanSubsystem>() : nullptr;
	if (!O || !Sub)
	{
		return FText::FromString(TEXT("-"));
	}
	const FSeaState& Sea = Sub->GetSeaState();
	float CurrentKn = 0.0f, CurrentTo = 0.0f;
	O->GetLiveCurrent(CurrentKn, CurrentTo);
	switch (static_cast<ECustomWeather>(Field))
	{
	case ECustomWeather::WindKn:	return FText::FromString(FString::Printf(TEXT("%.0f kn"), Sea.WindSpeedKn));
	case ECustomWeather::WindFrom:	return FText::FromString(FString::Printf(TEXT("from %03.0f"), Sea.WindFromDeg));
	case ECustomWeather::WaveHs:	return FText::FromString(FString::Printf(TEXT("%.2f m"), Sea.SignificantWaveHeight));
	case ECustomWeather::WaveTp:	return FText::FromString(FString::Printf(TEXT("%.1f s"), Sea.PeakPeriod));
	case ECustomWeather::SwellHs:	return FText::FromString(FString::Printf(TEXT("%.2f m"), Sea.SwellHeight));
	case ECustomWeather::SwellFrom:	return FText::FromString(FString::Printf(TEXT("from %03.0f"), Sea.SwellFromDeg));
	case ECustomWeather::CurrentKn:	return FText::FromString(FString::Printf(TEXT("%.2f kn"), CurrentKn));
	case ECustomWeather::CurrentTo:	return FText::FromString(FString::Printf(TEXT("to %03.0f"), CurrentTo));
	}
	return FText::GetEmpty();
}

void SWeatherPanel::Construct(const FArguments& InArgs)
{
	World = InArgs._World;
	OnCommand = InArgs._OnCommand;
	OnClose = InArgs._OnClose;
	const bool bCanEdit = InArgs._bCanEdit;

	auto Button = [this](const FString& Label, const FString& Command)
	{
		return SNew(SButton)
			.ButtonColorAndOpacity(FLinearColor(0.08f, 0.12f, 0.18f, 0.95f))
			.ContentPadding(FMargin(9.0f, 4.0f))
			.OnClicked_Lambda([this, Command]() { OnCommand.ExecuteIfBound(Command); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(FText::FromString(Label)).Font(Font(10, true)).ColorAndOpacity(FSlateColor(Soft))
			];
	};
	auto Label = [](const FString& Text, int32 Size = 10, bool bBold = false, FLinearColor Colour = Soft)
	{
		return SNew(STextBlock).Text(FText::FromString(Text)).Font(Font(Size, bBold)).ColorAndOpacity(FSlateColor(Colour));
	};

	TSharedRef<SVerticalBox> Body = SNew(SVerticalBox);
	Body->AddSlot().AutoHeight()[ Label(TEXT("Weather"), 18, true, FLinearColor::White) ];
	Body->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 10.0f)
	[
		SNew(STextBlock).Font(Font(11, true)).ColorAndOpacity(FSlateColor(Accent)).WrapTextAt(670.0f)
		.Text_Lambda([this]() { const AOceanSurface* O = Ocean(); return FText::FromString(O ? TEXT("Now: ") + O->GetWeatherModeText() : FString(TEXT("no ocean"))); })
	];

	if (bCanEdit)
	{
		// Steady seas and currents (the presets), and the changing weather.
		Body->AddSlot().AutoHeight()[ Label(TEXT("Steady sea"), 11, true, FLinearColor::White) ];
		Body->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 4.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[ Button(TEXT("Calm"), TEXT("Sea calm")) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(4.0f, 0.0f)[ Button(TEXT("Slight"), TEXT("Sea slight")) ]
			+ SHorizontalBox::Slot().AutoWidth()[ Button(TEXT("Moderate"), TEXT("Sea moderate")) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(4.0f, 0.0f)[ Button(TEXT("Rough"), TEXT("Sea rough")) ]
			+ SHorizontalBox::Slot().AutoWidth()[ Button(TEXT("Very rough"), TEXT("Sea veryrough")) ]
		];
		Body->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)[ Label(TEXT("Current")) ]
			+ SHorizontalBox::Slot().AutoWidth()[ Button(TEXT("None"), TEXT("Current none")) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(4.0f, 0.0f)[ Button(TEXT("Calm"), TEXT("Current calm")) ]
			+ SHorizontalBox::Slot().AutoWidth()[ Button(TEXT("Moderate"), TEXT("Current moderate")) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(4.0f, 0.0f)[ Button(TEXT("Strong"), TEXT("Current strong")) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(16.0f, 0.0f, 0.0f, 0.0f)[ Button(TEXT("Let it change from here"), TEXT("Weather changing")) ]
		];

		// The real weather of a place.
		Body->AddSlot().AutoHeight()[ Label(TEXT("Real weather now (Open-Meteo forecast models, followed hour by hour)"), 11, true, FLinearColor::White) ];
		Body->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 4.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton).ContentPadding(FMargin(8.0f, 4.0f))
				.OnClicked_Lambda([this]() { Site = (Site + GetRealWeatherSites().Num() - 1) % GetRealWeatherSites().Num(); return FReply::Handled(); })
				[ SNew(STextBlock).Text(FText::FromString(TEXT("<"))).Font(Font(10, true)) ]
			]
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(8.0f, 0.0f)
			[
				SNew(STextBlock).Font(Font(11, true)).ColorAndOpacity(FSlateColor(FLinearColor::White))
				.Text_Lambda([this]() { return FText::FromString(FString::Printf(TEXT("%d. %s"), Site + 1, GetRealWeatherSites()[Site].Name)); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton).ContentPadding(FMargin(8.0f, 4.0f))
				.OnClicked_Lambda([this]() { Site = (Site + 1) % GetRealWeatherSites().Num(); return FReply::Handled(); })
				[ SNew(STextBlock).Text(FText::FromString(TEXT(">"))).Font(Font(10, true)) ]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0.08f, 0.12f, 0.18f, 0.95f))
				.ContentPadding(FMargin(9.0f, 4.0f))
				.OnClicked_Lambda([this]() { OnCommand.ExecuteIfBound(FString::Printf(TEXT("RealWeather %d"), Site + 1)); return FReply::Handled(); })
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Use this place"))).Font(Font(10, true)).ColorAndOpacity(FSlateColor(Soft)) ]
			]
		];
		Body->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)[ Label(TEXT("or a point")) ]
			+ SHorizontalBox::Slot().FillWidth(1.0f)
			[
				SAssignNew(PointBox, SEditableTextBox)
				.HintText(FText::FromString(TEXT("latitude, longitude   e.g. -22.95, -43.15")))
				.Font(Font(10))
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0.08f, 0.12f, 0.18f, 0.95f))
				.ContentPadding(FMargin(9.0f, 4.0f))
				.OnClicked_Lambda([this]()
				{
					if (PointBox.IsValid() && !PointBox->GetText().IsEmpty())
					{
						OnCommand.ExecuteIfBound(TEXT("RealWeather ") + PointBox->GetText().ToString());
					}
					return FReply::Handled();
				})
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Use this point"))).Font(Font(10, true)).ColorAndOpacity(FSlateColor(Soft)) ]
			]
		];
	}
	Body->AddSlot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 10.0f)
	[
		SNew(STextBlock).Font(Font(10)).ColorAndOpacity(FSlateColor(Soft)).WrapTextAt(670.0f)
		.Text_Lambda([this]() { const AOceanSurface* O = Ocean(); return FText::FromString(O ? O->GetRealWeatherStatus() : FString()); })
	];

	if (bCanEdit)
	{
		// The editor: each step starts from the weather as it is now, and from then on it stays put (custom).
		Body->AddSlot().AutoHeight()[ Label(TEXT("Custom: change one thing at a time (the sea blends into it)"), 11, true, FLinearColor::White) ];
		struct FRow { const TCHAR* Name; ECustomWeather Field; const TCHAR* Key; float Step; };
		const FRow Rows[] = {
			{ TEXT("Wind"), ECustomWeather::WindKn, TEXT("wind"), 2.0f }, { TEXT("Wind direction"), ECustomWeather::WindFrom, TEXT("windfrom"), 15.0f },
			{ TEXT("Wind sea Hs"), ECustomWeather::WaveHs, TEXT("waves"), 0.25f }, { TEXT("Wind sea period"), ECustomWeather::WaveTp, TEXT("period"), 0.5f },
			{ TEXT("Swell Hs"), ECustomWeather::SwellHs, TEXT("swell"), 0.25f }, { TEXT("Swell direction"), ECustomWeather::SwellFrom, TEXT("swellfrom"), 15.0f },
			{ TEXT("Current"), ECustomWeather::CurrentKn, TEXT("current"), 0.25f }, { TEXT("Current direction"), ECustomWeather::CurrentTo, TEXT("currentto"), 15.0f },
		};
		for (int32 i = 0; i < UE_ARRAY_COUNT(Rows); i += 2)
		{
			TSharedRef<SHorizontalBox> Line = SNew(SHorizontalBox);
			for (int32 k = i; k < i + 2; ++k)
			{
				const FRow R = Rows[k];
				const int32 Field = int32(R.Field);
				Line->AddSlot().FillWidth(1.0f).Padding(0.0f, 2.0f, 12.0f, 2.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)[ Label(R.Name) ]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6.0f, 0.0f)
					[
						SNew(SBox).WidthOverride(72.0f)
						[
							SNew(STextBlock).Font(Font(10, true)).ColorAndOpacity(FSlateColor(FLinearColor::White)).Justification(ETextJustify::Right)
							.Text_Lambda([this, Field]() { return Value(Field); })
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()[ Button(TEXT("-"), FString::Printf(TEXT("CustomWeather %s %g"), R.Key, -R.Step)) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(3.0f, 0.0f, 0.0f, 0.0f)[ Button(TEXT("+"), FString::Printf(TEXT("CustomWeather %s %g"), R.Key, R.Step)) ]
				];
			}
			Body->AddSlot().AutoHeight()[ Line ];
		}
	}
	else
	{
		Body->AddSlot().AutoHeight()[ Label(TEXT("The host sets the weather.")) ];
	}
	Body->AddSlot().AutoHeight().HAlign(HAlign_Right).Padding(0.0f, 10.0f, 0.0f, 0.0f)
	[
		SNew(SButton)
		.ContentPadding(FMargin(16.0f, 4.0f))
		.OnClicked_Lambda([this]() { OnClose.ExecuteIfBound(); return FReply::Handled(); })
		[ SNew(STextBlock).Text(FText::FromString(TEXT("Close"))).Font(Font(12, true)) ]
	];

	ChildSlot
	.HAlign(HAlign_Center)
	.VAlign(VAlign_Center)
	[
		SNew(SBox)
		.WidthOverride(720.0f)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(Panel)
			.Padding(FMargin(22.0f, 18.0f))
			[
				Body
			]
		]
	];
}

FReply SWeatherPanel::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	const bool bTyping = PointBox.IsValid() && PointBox->HasAnyUserFocusOrFocusedDescendants();
	if (InKeyEvent.GetKey() == EKeys::Escape || (InKeyEvent.GetKey() == EKeys::O && !bTyping))
	{
		OnClose.ExecuteIfBound();
		return FReply::Handled();
	}
	return SCompoundWidget::OnKeyDown(MyGeometry, InKeyEvent);
}
