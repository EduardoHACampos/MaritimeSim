// MaritimeSim - the on-screen readouts: where vehicles write their lines, and the panel that draws them.

#include "UI/MaritimeHud.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

void UMaritimeHudSubsystem::Line(const UObject* WorldContext, int32 Key, float Duration, const FColor& Color, const FString& Text)
{
	const UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull) : nullptr;
	UMaritimeHudSubsystem* Hud = World ? World->GetSubsystem<UMaritimeHudSubsystem>() : nullptr;
	if (!Hud)
	{
		return;
	}
	FMaritimeHudLine L;
	L.Key = Key;
	L.Color = Color;
	L.Text = Text;
	if (Duration > 0.0f)
	{
		L.Expires = World->GetRealTimeSeconds() + Duration;
		if (Key >= 0)
		{
			Hud->Messages.RemoveAll([Key](const FMaritimeHudLine& M) { return M.Key == Key; });
		}
		Hud->Messages.Insert(L, 0);
		return;
	}
	if (Hud->ReadoutFrame != GFrameCounter)
	{
		Hud->Readouts.Reset();	// a new frame: the vehicle writes all its lines again
		Hud->ReadoutFrame = GFrameCounter;
	}
	Hud->Readouts.Add(L);
}

void UMaritimeHudSubsystem::GetReadouts(TArray<FMaritimeHudLine>& Out) const
{
	Out.Reset();
	if (GFrameCounter - ReadoutFrame > 2 || Detail != EDetail::Data)
	{
		return;	// nobody wrote lately (no vehicle on this machine, or the game is paused), or not on the data page
	}
	for (int32 i = Readouts.Num() - 1; i >= 0; --i)
	{
		Out.Add(Readouts[i]);
	}
}

void UMaritimeHudSubsystem::CycleDetail()
{
	Detail = Detail == EDetail::Console ? EDetail::Data : Detail == EDetail::Data ? EDetail::Off : EDetail::Console;
	Line(this, 1095, 3.0f, FColor::Cyan, Detail == EDetail::Console ? TEXT("HUD: operator screen   (I: all data and keys)")
		: Detail == EDetail::Data ? TEXT("HUD: all data and keys   (I: off)") : TEXT("HUD: off   (I: operator screen)"));
}

void UMaritimeHudSubsystem::GetMessages(TArray<FMaritimeHudLine>& Out)
{
	const double Now = GetWorld() ? GetWorld()->GetRealTimeSeconds() : 0.0;
	Messages.RemoveAll([Now](const FMaritimeHudLine& M) { return M.Expires < Now; });
	Out = Messages;
}

// --- Panel ---------------------------------------------------------------------------------------------------------

void SMaritimeHud::Construct(const FArguments& InArgs)
{
	World = InArgs._World;
	SetVisibility(EVisibility::HitTestInvisible);
}

int32 SMaritimeHud::OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out,
	int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	UMaritimeHudSubsystem* Hud = World.IsValid() ? World->GetSubsystem<UMaritimeHudSubsystem>() : nullptr;
	if (!Hud || !Hud->bVisible || Hud->Detail == UMaritimeHudSubsystem::EDetail::Console)
	{
		return LayerId;	// the operator screen (SConsoleOverlay) draws the messages itself
	}
	TArray<FMaritimeHudLine> Messages, Readouts;
	Hud->GetMessages(Messages);
	Hud->GetReadouts(Readouts);

	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Regular", 10);
	const FSlateFontInfo Bold = FCoreStyle::GetDefaultFontStyle("Bold", 11);
	const TSharedRef<FSlateFontMeasure> Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
	const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
	const float LineHeight = 17.0f;
	const float Pad = 8.0f;
	float Y = 0.0f;

	auto DrawBlock = [&](const TArray<FMaritimeHudLine>& Lines, bool bFirstBold)
	{
		if (Lines.Num() == 0)
		{
			return;
		}
		// Measured at the scale the text is drawn at (the UI scales with the window: ~0.67 at 720p), then back to layout
		// units: small fonts render a little wider than their unscaled measure, and the longest line ran out of the box.
		const float Scale = FMath::Max(Geometry.Scale, 0.1f);
		float Width = 0.0f;
		for (int32 i = 0; i < Lines.Num(); ++i)
		{
			Width = FMath::Max(Width, float(Measure->Measure(Lines[i].Text, bFirstBold && i == 0 ? Bold : Font, Scale).X) / Scale);
		}
		const FVector2f Size(Width + 2.0f * Pad, Lines.Num() * LineHeight + 2.0f * Pad);
		FSlateDrawElement::MakeBox(Out, LayerId, Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(FVector2f(0.0f, Y))), White,
			ESlateDrawEffect::None, FLinearColor(0.01f, 0.02f, 0.035f, 0.55f));
		for (int32 i = 0; i < Lines.Num(); ++i)
		{
			FSlateDrawElement::MakeText(Out, LayerId + 1,
				Geometry.ToPaintGeometry(FVector2f(Width, LineHeight), FSlateLayoutTransform(FVector2f(Pad, Y + Pad + i * LineHeight))),
				Lines[i].Text, bFirstBold && i == 0 ? Bold : Font, ESlateDrawEffect::None, FLinearColor(Lines[i].Color));
		}
		Y += Size.Y + 6.0f;
	};
	DrawBlock(Messages, false);
	DrawBlock(Readouts, true);
	return LayerId + 1;
}
