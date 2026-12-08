// MaritimeSim - navigation display: forward sonar picture and USBL position plot.

#include "UI/NavPanel.h"
#include "UI/MaritimeHud.h"
#include "Subsea/RovPawn.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/ForwardSonarComponent.h"
#include "Subsea/UsblComponent.h"
#include "Vessels/VesselPawn.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

namespace
{
	const FLinearColor PanelColor(0.01f, 0.02f, 0.035f, 0.78f);
	const FLinearColor Grid(0.45f, 0.75f, 0.9f, 0.35f);
	const FLinearColor Label(0.72f, 0.8f, 0.88f, 1.0f);
	const FLinearColor Accent(1.0f, 0.62f, 0.1f, 1.0f);
}

void SNavPanel::Construct(const FArguments& InArgs)
{
	World = InArgs._World;
	SetVisibility(EVisibility::HitTestInvisible);
	SonarBrush.DrawAs = ESlateBrushDrawType::Image;
	SonarBrush.ImageSize = FVector2D(UForwardSonarComponent::ImageWidth, UForwardSonarComponent::ImageHeight);
}

ARovPawn* SNavPanel::FindRov(const UWorld* InWorld)
{
	const APlayerController* PC = InWorld ? InWorld->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC ? PC->GetPawn() : nullptr;
	if (ARovPawn* Rov = Cast<ARovPawn>(Pawn))
	{
		return Rov;
	}
	if (const AVesselPawn* Vessel = Cast<AVesselPawn>(Pawn))
	{
		const ALarsSystem* Lars = Vessel->GetLars();
		return Lars ? Lars->GetRov() : nullptr;
	}
	return nullptr;
}

int32 SNavPanel::OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out,
	int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	const UMaritimeHudSubsystem* Hud = World.IsValid() ? World->GetSubsystem<UMaritimeHudSubsystem>() : nullptr;
	ARovPawn* Rov = FindRov(World.Get());
	if (!Hud || !Hud->bVisible || !Hud->bNavPanel || !Rov || !Rov->GetSonar() || !Rov->GetUsbl())
	{
		return LayerId;
	}
	const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Regular", 9);
	const FSlateFontInfo Bold = FCoreStyle::GetDefaultFontStyle("Bold", 10);

	auto Box = [&](const FVector2f& At, const FVector2f& Size, const FLinearColor& Color, int32 Layer, const FSlateBrush* Brush)
	{
		FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(At)), Brush, ESlateDrawEffect::None, Color);
	};
	auto Text = [&](const FVector2f& At, const FString& String, const FLinearColor& Color, const FSlateFontInfo& InFont)
	{
		FSlateDrawElement::MakeText(Out, LayerId + 3, Geometry.ToPaintGeometry(FVector2f(400.0f, 16.0f), FSlateLayoutTransform(At)), String, InFont, ESlateDrawEffect::None, Color);
	};
	auto Lines = [&](const TArray<FVector2f>& Points, const FLinearColor& Color, float Thickness)
	{
		FSlateDrawElement::MakeLines(Out, LayerId + 2, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true, Thickness);
	};

	Box(FVector2f::ZeroVector, FVector2f(Width, Height), PanelColor, LayerId, White);

	// --- Forward sonar --------------------------------------------------------------------------------------------
	UForwardSonarComponent* Sonar = Rov->GetSonar();
	Sonar->KeepAlive();
	const FVector2f SonarAt(10.0f, 34.0f);
	const float Scale = 320.0f / UForwardSonarComponent::ImageWidth;	// picture drawn 320 px wide
	const FVector2f SonarSize(UForwardSonarComponent::ImageWidth * Scale, UForwardSonarComponent::ImageHeight * Scale);
	const FVector2f Apex(SonarAt.X + UForwardSonarComponent::ApexX * Scale, SonarAt.Y + UForwardSonarComponent::ApexY * Scale);
	const float FullRange = Sonar->GetRangePixels() * Scale;
	const float HalfFov = Sonar->FieldOfViewDeg * 0.5f;

	Text(FVector2f(10.0f, 6.0f), FString::Printf(TEXT("SONAR   range %.0f m   %s"), Sonar->RangeM, *Sonar->GetAheadText()), FLinearColor::White, Bold);
	if (UTexture2D* Picture = Sonar->GetImage())
	{
		if (SonarBrush.GetResourceObject() != Picture)
		{
			SonarBrush.SetResourceObject(Picture);
		}
		Box(SonarAt, SonarSize, FLinearColor::White, LayerId + 1, &SonarBrush);
	}
	auto Polar = [&](float BearingDeg, float RangeFraction)
	{
		const float A = FMath::DegreesToRadians(BearingDeg);
		return Apex + FVector2f(FMath::Sin(A), -FMath::Cos(A)) * (FullRange * RangeFraction);
	};
	for (int32 Ring = 1; Ring <= 4; ++Ring)
	{
		TArray<FVector2f> Arc;
		for (int32 i = 0; i <= 24; ++i)
		{
			Arc.Add(Polar(-HalfFov + 2.0f * HalfFov * i / 24.0f, Ring * 0.25f));
		}
		Lines(Arc, Grid, 1.0f);
		Text(Polar(0.0f, Ring * 0.25f) + FVector2f(3.0f, 1.0f), FString::Printf(TEXT("%.0f"), Sonar->RangeM * Ring * 0.25f), Label, Font);
	}
	for (float Bearing = -60.0f; Bearing <= 60.0f; Bearing += 30.0f)
	{
		if (FMath::Abs(Bearing) <= HalfFov)
		{
			Lines({ Apex, Polar(Bearing, 1.0f) }, Grid, 1.0f);
		}
	}

	// --- USBL plot (north up, ship's transceiver in the middle) -----------------------------------------------------
	const UUsblComponent* Usbl = Rov->GetUsbl();
	const FVector2f Centre(470.0f, 138.0f);
	const float PlotRadius = 86.0f;
	const AActor* Ship = Usbl->GetVessel();
	const FVector Head = Ship ? Ship->GetActorLocation() : FVector::ZeroVector;

	if (Usbl->HasFix())
	{
		const FUsblFix& Last = Usbl->GetLastFix();
		Text(FVector2f(345.0f, 6.0f), FString::Printf(TEXT("USBL   %.1f m   brg %03.0f   depth %.1f m"), Last.SlantRangeM, Last.BearingDeg, Last.DepthM), FLinearColor::White, Bold);
		Text(FVector2f(345.0f, 24.0f), Usbl->GetStatus().IsEmpty()
			? FString::Printf(TEXT("fix %.1f s ago   +-%.1f m"), Usbl->GetFixAge(), Usbl->GetExpectedErrorM()) : Usbl->GetStatus(),
			Usbl->GetFixAge() > 5.0f ? Accent : Label, Font);
	}
	else
	{
		Text(FVector2f(345.0f, 6.0f), TEXT("USBL   no fix"), FLinearColor::White, Bold);
		Text(FVector2f(345.0f, 24.0f), Usbl->GetStatus(), Accent, Font);
	}

	// Scale: the smallest standard range that keeps the latest fix inside.
	float Horizontal = 10.0f;
	if (Usbl->HasFix())
	{
		Horizontal = FVector::Dist2D(Usbl->GetLastFix().Position, Head) / 100.0f;
	}
	float PlotRange = 1000.0f;
	for (const float Step : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f })
	{
		if (Horizontal * 1.2f <= Step)
		{
			PlotRange = Step;
			break;
		}
	}
	const float CmToPixels = PlotRadius / (PlotRange * 100.0f);
	auto Plot = [&](const FVector& WorldPoint)
	{
		// North (+X) up, east (+Y) to the right.
		return Centre + FVector2f(float(WorldPoint.Y - Head.Y), -float(WorldPoint.X - Head.X)) * CmToPixels;
	};
	for (int32 Ring = 1; Ring <= 2; ++Ring)
	{
		TArray<FVector2f> Circle;
		for (int32 i = 0; i <= 48; ++i)
		{
			const float A = UE_TWO_PI * i / 48.0f;
			Circle.Add(Centre + FVector2f(FMath::Sin(A), -FMath::Cos(A)) * (PlotRadius * Ring * 0.5f));
		}
		Lines(Circle, Grid, 1.0f);
		Text(Centre + FVector2f(4.0f, -PlotRadius * Ring * 0.5f - 1.0f), FString::Printf(TEXT("%.0f m"), PlotRange * Ring * 0.5f), Label, Font);
	}
	Text(Centre + FVector2f(PlotRadius - 6.0f, -PlotRadius - 2.0f), TEXT("N up"), Label, Font);

	if (Ship)
	{
		// The ship's outline, turned to its heading.
		const UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Ship->GetRootComponent());
		const FVector Extent = Hull ? Hull->CalcBounds(FTransform::Identity).BoxExtent : FVector(1800.0, 480.0, 300.0);
		const FRotator Yaw(0.0, Ship->GetActorRotation().Yaw, 0.0);
		const FVector Local[] = { FVector(Extent.X, 0, 0), FVector(Extent.X * 0.55, Extent.Y, 0), FVector(-Extent.X, Extent.Y, 0),
			FVector(-Extent.X, -Extent.Y, 0), FVector(Extent.X * 0.55, -Extent.Y, 0), FVector(Extent.X, 0, 0) };
		TArray<FVector2f> Outline;
		for (const FVector& P : Local)
		{
			Outline.Add(Plot(Head + Yaw.RotateVector(P)));
		}
		Lines(Outline, FLinearColor(0.9f, 0.95f, 1.0f, 0.9f), 1.5f);
	}

	// The fixes: a trail fading with age; outliers in red. The newest one larger, with the ROV's heading.
	const TArray<FUsblFix>& Fixes = Usbl->GetFixes();
	const double Now = World->GetTimeSeconds();
	for (int32 i = 0; i < Fixes.Num(); ++i)
	{
		const FUsblFix& Fix = Fixes[i];
		const FVector2f P = Plot(Fix.Position);
		if (FVector2f::Distance(P, Centre) > PlotRadius + 4.0f)
		{
			continue;
		}
		const bool bLast = i == Fixes.Num() - 1;
		const float Fade = FMath::Clamp(1.0f - float(Now - Fix.Time) / 240.0f, 0.15f, 1.0f);
		const float Dot = bLast ? 6.0f : 3.0f;
		const FLinearColor Color = Fix.bOutlier ? FLinearColor(1.0f, 0.2f, 0.15f, Fade) : (bLast ? Accent : FLinearColor(0.35f, 0.9f, 0.45f, Fade * 0.8f));
		Box(P - FVector2f(Dot * 0.5f), FVector2f(Dot), Color, LayerId + 2, White);
		if (bLast)
		{
			const FVector Ahead = FRotator(0.0, Rov->GetActorRotation().Yaw, 0.0).Vector();
			Lines({ P, P + FVector2f(float(Ahead.Y), -float(Ahead.X)) * 14.0f }, Accent, 1.5f);
		}
	}
	return LayerId + 3;
}
