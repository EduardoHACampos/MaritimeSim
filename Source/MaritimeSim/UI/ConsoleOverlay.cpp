// MaritimeSim - the operators' screens: the ROV pilot's video overlay, the ship's conning display, the LARS console.

#include "UI/ConsoleOverlay.h"
#include "UI/MaritimeHud.h"
#include "Subsea/RovPawn.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/OceanSurface.h"
#include "Environment/Seabed.h"
#include "EngineUtils.h"
#include "Network/MaritimePlayerController.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Misc/DateTime.h"

namespace
{
	// Video overlays are white text on a thin dark backing (readable on any picture); colour only means something:
	// cyan = an automatic target, green = on / good, amber = attention, red = alarm.
	const FLinearColor TextColor(0.93f, 0.96f, 1.0f, 1.0f);
	const FLinearColor LabelColor(0.6f, 0.74f, 0.85f, 1.0f);
	const FLinearColor Dim(0.45f, 0.52f, 0.58f, 1.0f);
	const FLinearColor Cyan(0.3f, 0.88f, 1.0f, 1.0f);
	const FLinearColor Green(0.25f, 0.92f, 0.42f, 1.0f);
	const FLinearColor Amber(1.0f, 0.68f, 0.12f, 1.0f);
	const FLinearColor Red(1.0f, 0.3f, 0.25f, 1.0f);
	const FLinearColor Backing(0.01f, 0.02f, 0.035f, 0.5f);
	const FLinearColor BackingDark(0.005f, 0.01f, 0.02f, 0.72f);

	FString LastPrompt;

	float Wrap360(float Deg) { return FMath::Fmod(FMath::Fmod(Deg, 360.0f) + 360.0f, 360.0f); }

	/** Compass bearing from one point to another: 0 = +X = north, clockwise. */
	float Bearing(const FVector& From, const FVector& To)
	{
		return Wrap360(FMath::RadiansToDegrees(FMath::Atan2(To.Y - From.Y, To.X - From.X)));
	}

	FSlateFontInfo Font(const TCHAR* Face, int32 Size) { return FCoreStyle::GetDefaultFontStyle(Face, Size); }

	/** Values that print as 0.0 shown without the sign ("-0.0" on a gauge looks like a fault). */
	double NoNegZero(double V) { return FMath::Abs(V) < 0.05 ? 0.0 : V; }

	/** "R/V Gunnerus (NTNU)  -  36 m research vessel, 544 t" -> "R/V Gunnerus (NTNU)": the name, not the description. */
	FString ShortName(const FString& Name)
	{
		FString Left, Right;
		return Name.Split(TEXT(" - "), &Left, &Right) ? Left.TrimEnd() : Name.Left(28);
	}

	/** A mark on the heading tape: a bearing with a short name (AH target, the ship, the recovery ring...). */
	struct FBug
	{
		float Deg;
		FString Tag;
		FLinearColor Color;
	};
}

FString SConsoleOverlay::GetLastPrompt()
{
	return LastPrompt;
}

// --- Drawing helpers --------------------------------------------------------------------------------------------------

struct SConsoleOverlay::FPainter
{
	FSlateWindowElementList& Out;
	const FGeometry& Geo;
	int32 Layer;
	const FSlateBrush* White;
	TSharedRef<FSlateFontMeasure> Measure;
	float Scale;
	FVector2f Size;

	void Box(const FVector2f& At, const FVector2f& S, const FLinearColor& C, int32 Up = 0) const
	{
		FSlateDrawElement::MakeBox(Out, Layer + Up, Geo.ToPaintGeometry(S, FSlateLayoutTransform(At)), White, ESlateDrawEffect::None, C);
	}
	/** Text width in layout units, measured at the scale it is drawn at (small fonts render wider than their unscaled measure). */
	float Width(const FString& S, const FSlateFontInfo& F) const
	{
		return float(Measure->Measure(S, F, Scale).X) / Scale;
	}
	void Text(const FVector2f& At, const FString& S, const FSlateFontInfo& F, const FLinearColor& C) const
	{
		FSlateDrawElement::MakeText(Out, Layer + 3, Geo.ToPaintGeometry(FVector2f(Width(S, F) + 4.0f, F.Size * 1.7f), FSlateLayoutTransform(At)),
			S, F, ESlateDrawEffect::None, C);
	}
	void TextCentred(float X, float Y, const FString& S, const FSlateFontInfo& F, const FLinearColor& C) const
	{
		Text(FVector2f(X - Width(S, F) * 0.5f, Y), S, F, C);
	}
	void TextRight(float X, float Y, const FString& S, const FSlateFontInfo& F, const FLinearColor& C) const
	{
		Text(FVector2f(X - Width(S, F), Y), S, F, C);
	}
	void Lines(const TArray<FVector2f>& Points, const FLinearColor& C, float Thickness = 1.5f) const
	{
		FSlateDrawElement::MakeLines(Out, Layer + 2, Geo.ToPaintGeometry(), Points, ESlateDrawEffect::None, C, true, Thickness);
	}
	void Frame(const FVector2f& At, const FVector2f& S, const FLinearColor& C, float Thickness = 1.0f) const
	{
		Lines({ At, At + FVector2f(S.X, 0.0f), At + S, At + FVector2f(0.0f, S.Y), At }, C, Thickness);
	}
	/** Small filled-looking triangle pointing up (+1) or down (-1). */
	void Arrow(const FVector2f& Tip, float Dir, float SizePx, const FLinearColor& C) const
	{
		for (float k = 0.0f; k <= SizePx; k += 1.0f)
		{
			const float Y = Tip.Y + Dir * k;
			Lines({ FVector2f(Tip.X - k * 0.6f, Y), FVector2f(Tip.X + k * 0.6f, Y) }, C, 1.0f);
		}
	}
	/** A lit button: green when on, dark when off (the auto functions on a pilot's touch panel). */
	void Lamp(const FVector2f& At, const FVector2f& S, const FString& Label, bool bOn, const FLinearColor& OnColor) const
	{
		Box(At, S, bOn ? FLinearColor(OnColor.R * 0.75f, OnColor.G * 0.75f, OnColor.B * 0.75f, 0.85f) : Backing);
		Frame(At, S, bOn ? OnColor : Dim);
		const FSlateFontInfo F = Font(TEXT("Bold"), 10);
		TextCentred(At.X + S.X * 0.5f, At.Y + (S.Y - 14.0f) * 0.5f, Label, F, bOn ? FLinearColor(0.02f, 0.05f, 0.03f) : Dim);
	}
	/** Text wrapped to a width, one string per line. */
	TArray<FString> Wrap(const FString& S, const FSlateFontInfo& F, float MaxWidth) const
	{
		TArray<FString> Words, Result;
		S.ParseIntoArray(Words, TEXT(" "));
		FString Line;
		for (const FString& W : Words)
		{
			const FString Try = Line.IsEmpty() ? W : Line + TEXT(" ") + W;
			if (!Line.IsEmpty() && Width(Try, F) > MaxWidth)
			{
				Result.Add(Line);
				Line = W;
			}
			else
			{
				Line = Try;
			}
		}
		if (!Line.IsEmpty())
		{
			Result.Add(Line);
		}
		return Result;
	}

	/**
	 * Heading tape, the compass strip across the top of every pilot screen: 120 degrees visible, ticks every 5, labels
	 * every 30 (N E S W in white), the heading in a box under the centre mark. Bugs are bearings of interest; one that
	 * is off the tape sits at its edge with an arrow-like "<" or ">" so the pilot knows which way to turn.
	 */
	void HeadingTape(float CentreX, float Y, float W, float Heading, const TArray<FBug>& Bugs) const
	{
		const float H = 34.0f;
		const float PxPerDeg = W / 120.0f;
		const float Left = CentreX - W * 0.5f;
		Box(FVector2f(Left, Y), FVector2f(W, H), Backing);
		const FSlateFontInfo Small = Font(TEXT("Mono"), 10);
		const FSlateFontInfo Cardinal = Font(TEXT("Bold"), 12);
		for (int32 D = FMath::CeilToInt((Heading - 58.0f) / 5.0f) * 5; D <= Heading + 58.0f; D += 5)
		{
			const float X = CentreX + (D - Heading) * PxPerDeg;
			const int32 Deg = ((D % 360) + 360) % 360;
			Lines({ FVector2f(X, Y + H), FVector2f(X, Y + H - (Deg % 10 == 0 ? 10.0f : 5.0f)) }, LabelColor, 1.2f);
			if (Deg % 30 == 0)
			{
				const bool bMain = Deg % 90 == 0;
				const FString Label = Deg == 0 ? TEXT("N") : Deg == 90 ? TEXT("E") : Deg == 180 ? TEXT("S") : Deg == 270 ? TEXT("W") : FString::Printf(TEXT("%03d"), Deg);
				TextCentred(X, Y + 3.0f, Label, bMain ? Cardinal : Small, bMain ? TextColor : LabelColor);
			}
		}
		// Off-tape tags line up along each edge instead of being drawn on top of each other ("< RING" + "< SHIP" made "< RHIB").
		float LeftCursor = Left + 4.0f;
		float RightCursor = Left + W - 4.0f;
		for (const FBug& Bug : Bugs)
		{
			const float Delta = FMath::FindDeltaAngleDegrees(Heading, Bug.Deg);
			const FSlateFontInfo TagFont = Font(TEXT("Bold"), 9);
			if (FMath::Abs(Delta) <= 57.0f)
			{
				const float X = CentreX + Delta * PxPerDeg;
				// Lower half only, so the degree labels along the top stay readable; the name under the tape.
				Box(FVector2f(X - 1.5f, Y + H * 0.45f), FVector2f(3.0f, H * 0.55f), Bug.Color, 1);
				TextCentred(X, Y + H + 2.0f, Bug.Tag, TagFont, Bug.Color);
			}
			else
			{
				const bool bRight = Delta > 0.0f;
				const FString EdgeTag = bRight ? Bug.Tag + TEXT(" >") : TEXT("< ") + Bug.Tag;
				const float TagWidth = Width(EdgeTag, TagFont);
				const float X = bRight ? RightCursor - TagWidth : LeftCursor;
				Text(FVector2f(X, Y + H + 2.0f), EdgeTag, TagFont, Bug.Color);
				(bRight ? RightCursor : LeftCursor) += (bRight ? -1.0f : 1.0f) * (TagWidth + 10.0f);
			}
		}
		// Lubber line and the heading in figures.
		Arrow(FVector2f(CentreX, Y + H - 9.0f), 1.0f, 8.0f, TextColor);
		const FSlateFontInfo Big = Font(TEXT("Mono"), 15);
		const FString Value = FString::Printf(TEXT("%05.1f"), Wrap360(Heading));
		const float BoxW = Width(Value, Big) + 18.0f;
		Box(FVector2f(CentreX - BoxW * 0.5f, Y + H + 16.0f), FVector2f(BoxW, 26.0f), BackingDark);
		Frame(FVector2f(CentreX - BoxW * 0.5f, Y + H + 16.0f), FVector2f(BoxW, 26.0f), TextColor);
		TextCentred(CentreX, Y + H + 18.0f, Value, Big, TextColor);
	}

	/** Large figure with its label above it (depth, altitude, speed), and an optional small note to its right. */
	void BigReading(const FVector2f& At, const FString& Label, const FString& Value, const FLinearColor& ValueColor, const FString& Note = FString(), const FLinearColor& NoteColor = Cyan) const
	{
		Text(At, Label, Font(TEXT("Bold"), 9), LabelColor);
		const FSlateFontInfo Big = Font(TEXT("Mono"), 24);
		Text(At + FVector2f(0.0f, 12.0f), Value, Big, ValueColor);
		if (!Note.IsEmpty())
		{
			Text(At + FVector2f(Width(Value, Big) + 12.0f, 24.0f), Note, Font(TEXT("Mono"), 11), NoteColor);
		}
	}
};

// --- Widget ---------------------------------------------------------------------------------------------------------------

void SConsoleOverlay::Construct(const FArguments& InArgs)
{
	World = InArgs._World;
	SetVisibility(EVisibility::HitTestInvisible);
}

int32 SConsoleOverlay::OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out,
	int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	UWorld* W = World.Get();
	UMaritimeHudSubsystem* Hud = W ? W->GetSubsystem<UMaritimeHudSubsystem>() : nullptr;
	if (!Hud || !Hud->bVisible || Hud->Detail != UMaritimeHudSubsystem::EDetail::Console)
	{
		LastPrompt.Reset();
		return LayerId;
	}
	FPainter P{ Out, Geometry, LayerId, FCoreStyle::Get().GetBrush("WhiteBrush"), FSlateApplication::Get().GetRenderer()->GetFontMeasureService(),
		FMath::Max(Geometry.Scale, 0.1f), FVector2f(Geometry.GetLocalSize()) };

	// What this player sits at: their vehicle, or a crew station (the arm co-pilot watches the ROV's cameras, the LARS
	// operator works the ship's LARS console). A free camera gets only the messages.
	const AMaritimePlayerController* PC = Cast<AMaritimePlayerController>(W->GetFirstPlayerController());
	const APawn* Pawn = PC ? PC->GetPawn() : nullptr;
	if (PC && PC->GetStation() == ECrewStation::ArmCoPilot && Cast<ARovPawn>(PC->GetStationTarget()))
	{
		PaintRov(P, *Cast<ARovPawn>(PC->GetStationTarget()), true);
	}
	else if (PC && PC->GetStation() == ECrewStation::LarsOperator && Cast<AVesselPawn>(PC->GetStationTarget()))
	{
		PaintVessel(P, *Cast<AVesselPawn>(PC->GetStationTarget()), true);
	}
	else if (const ARovPawn* Rov = Cast<ARovPawn>(Pawn))
	{
		PaintRov(P, *Rov, false);
	}
	else if (const AVesselPawn* Vessel = Cast<AVesselPawn>(Pawn))
	{
		PaintVessel(P, *Vessel, false);
	}
	else
	{
		PaintBottom(P, FString(), TEXT("I data + keys   O menu   Insert back"), FString(), TextColor);
	}
	return LayerId + 4;
}

void SConsoleOverlay::PaintBottom(FPainter& P, const FString& Left, const FString& Right, const FString& Prompt, const FLinearColor& PromptColor) const
{
	const float W = P.Size.X, H = P.Size.Y;

	// The data strip, the line a survey overlay records along the bottom of the video.
	P.Box(FVector2f(0.0f, H - StripHeight), FVector2f(W, StripHeight), BackingDark);
	const FSlateFontInfo Mono = Font(TEXT("Mono"), 10);
	P.Text(FVector2f(12.0f, H - StripHeight + 7.0f), Left, Mono, TextColor);
	// The key hints only where they do not run into the data (a small window, a long line): the data come first.
	if (12.0f + P.Width(Left, Mono) + 30.0f + P.Width(Right, Mono) <= W - 12.0f)
	{
		P.TextRight(W - 12.0f, H - StripHeight + 7.0f, Right, Mono, LabelColor);
	}

	// What to do next, just above it in the middle (alarms first).
	LastPrompt = Prompt;
	if (!Prompt.IsEmpty())
	{
		const FSlateFontInfo Bold = Font(TEXT("Bold"), 14);
		const float TextW = P.Width(Prompt, Bold);
		const FVector2f At(W * 0.5f - TextW * 0.5f - 14.0f, H - StripHeight - 50.0f);
		P.Box(At, FVector2f(TextW + 28.0f, 34.0f), BackingDark);
		P.Frame(At, FVector2f(TextW + 28.0f, 34.0f), PromptColor, 1.5f);
		P.Text(At + FVector2f(14.0f, 6.0f), Prompt, Bold, PromptColor);
	}

	// Messages (LARS, autopilots, the menu...) under the heading readout, newest on top, wrapped to the free width.
	if (UMaritimeHudSubsystem* Hud = World.IsValid() ? World->GetSubsystem<UMaritimeHudSubsystem>() : nullptr)
	{
		TArray<FMaritimeHudLine> Messages;
		Hud->GetMessages(Messages);
		const FSlateFontInfo Regular = Font(TEXT("Regular"), 11);
		float Y = 102.0f;
		for (int32 i = 0; i < Messages.Num() && i < 3; ++i)
		{
			for (const FString& Line : P.Wrap(Messages[i].Text, Regular, 900.0f))
			{
				const float TextW = P.Width(Line, Regular);
				P.Box(FVector2f(W * 0.5f - TextW * 0.5f - 10.0f, Y), FVector2f(TextW + 20.0f, 21.0f), Backing);
				P.TextCentred(W * 0.5f, Y + 2.0f, Line, Regular, FLinearColor(Messages[i].Color));
				Y += 22.0f;
			}
			Y += 3.0f;
		}
	}
}

// --- ROV pilot ------------------------------------------------------------------------------------------------------------

void SConsoleOverlay::PaintRov(FPainter& P, const ARovPawn& Rov, bool bCoPilot) const
{
	const float W = P.Size.X, H = P.Size.Y;
	const ALarsSystem* Lars = Rov.FindLars();
	const float Depth = Rov.GetDepthM();
	const float Altitude = Rov.GetAltitudeM();
	const float Heading = Rov.GetHeadingDeg();
	const FVector Location = Rov.GetActorLocation();
	const bool bDocked = Rov.bDocked || Rov.bDocking;

	// Heading tape with the bearings that matter: the auto-heading target, the ship, the recovery ring.
	TArray<FBug> Bugs;
	if (Rov.bAutoHeading)
	{
		Bugs.Add({ Rov.TargetHeading, TEXT("AH"), Cyan });
	}
	if (Rov.HomeVessel && !bDocked)
	{
		Bugs.Add({ Bearing(Location, Rov.HomeVessel->GetActorLocation()), TEXT("SHIP"), Amber });
	}
	FVector ZoneCentre = FVector::ZeroVector;
	double ZoneRadius = 0.0, ZoneHalfHeight = 0.0;
	const bool bZone = Lars && Lars->GetRecoveryZone(ZoneCentre, ZoneRadius, ZoneHalfHeight);
	const double ZoneDistance = bZone ? Lars->GetRovDistanceToRecoveryZone() : -1.0;
	if (bZone && ZoneDistance > 0.0)
	{
		Bugs.Add({ Bearing(Location, ZoneCentre), Lars->bUseTms ? TEXT("TMS") : TEXT("RING"), FLinearColor(1.0f, 0.85f, 0.2f) });
	}
	P.HeadingTape(W * 0.5f, 14.0f, 620.0f, Heading, Bugs);

	// The ring where the camera sees it, as a diamond with the distance: in murky water the marker itself fades out
	// beyond 10-15 m like everything else, and this keeps showing where to go (a game's waypoint).
	if (bZone && ZoneDistance > 0.0)
	{
		const APlayerController* Viewer = World->GetFirstPlayerController();
		FVector2D Screen;
		if (Viewer && Viewer->ProjectWorldLocationToScreen(ZoneCentre, Screen, true))
		{
			const FVector2f At = FVector2f(Screen) / P.Scale;
			if (At.X > 0.0f && At.Y > 0.0f && At.X < W && At.Y < H)
			{
				const FLinearColor Ring(1.0f, 0.85f, 0.2f);
				const float S = 11.0f;
				P.Lines({ At + FVector2f(0.0f, -S), At + FVector2f(S, 0.0f), At + FVector2f(0.0f, S), At + FVector2f(-S, 0.0f), At + FVector2f(0.0f, -S) }, Ring, 2.0f);
				P.TextCentred(At.X, At.Y + S + 3.0f, FString::Printf(TEXT("%s %.0f m"), Lars->bUseTms ? TEXT("TMS") : TEXT("RING"), ZoneDistance), Font(TEXT("Bold"), 10), Ring);
			}
		}
	}

	// Depth and altitude, large, top left; the hold targets beside them in cyan.
	const float Vz = Rov.GetVelocity().Z / 100.0f;
	P.Box(FVector2f(12.0f, 10.0f), FVector2f(300.0f, 128.0f), Backing);
	P.BigReading(FVector2f(24.0f, 16.0f), TEXT("DEPTH"), Depth < -0.3f ? FString(TEXT("  in air")) : FString::Printf(TEXT("%6.1f m"), FMath::Max(Depth, 0.0f)), TextColor,
		Rov.bAutoDepth ? FString::Printf(TEXT("AD %.1f"), Rov.TargetDepth) : FString());
	P.BigReading(FVector2f(24.0f, 74.0f), TEXT("ALTITUDE"), Altitude >= 0.0f && Altitude < 150.0f ? FString::Printf(TEXT("%6.1f m"), Altitude) : FString(TEXT("  --.- m")),
		Altitude >= 0.0f && Altitude < 1.0f ? Amber : TextColor, Rov.bAutoAltitude ? FString::Printf(TEXT("AA %.1f"), Rov.TargetAltitude) : FString());
	// Vertical speed: an arrow and the rate, so a drift up or down shows at a glance.
	if (FMath::Abs(Vz) >= 0.02f)
	{
		P.Arrow(FVector2f(250.0f, Vz > 0.0f ? 40.0f : 58.0f), Vz > 0.0f ? 1.0f : -1.0f, 9.0f, LabelColor);
	}
	P.TextRight(300.0f, 62.0f, FString::Printf(TEXT("%.2f m/s"), FMath::Abs(Vz)), Font(TEXT("Mono"), 9), LabelColor);

	// The auto functions, as lit buttons; the modes that change what the sticks do, in amber.
	const FVector2f LampSize(140.0f, 24.0f);
	float Y = 150.0f;
	const TPair<const TCHAR*, bool> Autos[] = { { TEXT("AUTO HDG  H"), Rov.bAutoHeading }, { TEXT("AUTO DEPTH  J"), Rov.bAutoDepth },
		{ TEXT("AUTO ALT  K"), Rov.bAutoAltitude }, { TEXT("POS HOLD  G"), Rov.bStationKeeping } };
	for (int32 i = 0; i < 4; ++i)
	{
		P.Lamp(FVector2f(12.0f + (i % 2) * (LampSize.X + 8.0f), Y + (i / 2) * (LampSize.Y + 6.0f)), LampSize, Autos[i].Key, Autos[i].Value, Green);
	}
	Y += 2.0f * (LampSize.Y + 6.0f) + 4.0f;
	if (Rov.bArmMode)
	{
		P.Lamp(FVector2f(12.0f, Y), FVector2f(2.0f * LampSize.X + 8.0f, LampSize.Y), TEXT("ARM WORK - sticks run the arm (M)"), true, Amber);
		Y += LampSize.Y + 6.0f;
	}
	if (Rov.IsArcade())
	{
		P.Lamp(FVector2f(12.0f, Y), FVector2f(2.0f * LampSize.X + 8.0f, LampSize.Y), TEXT("ARCADE - no physics (P)"), true, Amber);
		Y += LampSize.Y + 6.0f;
	}
	if (bCoPilot)
	{
		P.Lamp(FVector2f(12.0f, Y), FVector2f(2.0f * LampSize.X + 8.0f, LampSize.Y), TEXT("ARM CO-PILOT - Tab: leave"), true, Cyan);
		Y += LampSize.Y + 6.0f;
	}

	// Manipulator: shown while it matters (out of its stow, arm work, the co-pilot's station).
	const UManipulatorArmComponent* Arm = Rov.GetManipulator();
	if (Arm && Arm->BaseMesh && (bCoPilot || Rov.bArmMode || !Arm->IsStowed()))
	{
		Y += 6.0f;
		P.Box(FVector2f(12.0f, Y), FVector2f(2.0f * LampSize.X + 8.0f, 74.0f), Backing);
		P.Text(FVector2f(22.0f, Y + 5.0f), TEXT("MANIPULATOR"), Font(TEXT("Bold"), 9), LabelColor);
		P.TextRight(12.0f + 2.0f * LampSize.X, Y + 5.0f, Arm->IsStowing() ? TEXT("STOWING") : Arm->IsStowed() ? TEXT("STOWED") : TEXT("OUT  (B: stow)"),
			Font(TEXT("Bold"), 9), Arm->IsStowed() ? Green : Amber);
		const FSlateFontInfo Mono = Font(TEXT("Mono"), 10);
		P.Text(FVector2f(22.0f, Y + 22.0f), FString::Printf(TEXT("SWING %+4.0f  SHLD %+4.0f  ELB %+4.0f"), Arm->GetJointAngle(EArmJoint::Slew),
			Arm->GetJointAngle(EArmJoint::Shoulder), Arm->GetJointAngle(EArmJoint::Elbow)), Mono, TextColor);
		P.Text(FVector2f(22.0f, Y + 40.0f), FString::Printf(TEXT("WRIST %+4.0f  ROT  %+4.0f  JAW %4.1f cm"), Arm->GetJointAngle(EArmJoint::WristPitch),
			FMath::UnwindDegrees(Arm->GetJointAngle(EArmJoint::WristRotate)), Arm->GetJawOpeningCm()), Mono, TextColor);
	}

	// Bottom left: attitude and thrusters, the two things a pilot glances at while flying close to structures.
	const FVector2f PanelAt(12.0f, H - StripHeight - 12.0f - 132.0f);
	P.Box(PanelAt, FVector2f(296.0f, 132.0f), Backing);
	{
		const FVector2f C = PanelAt + FVector2f(62.0f, 58.0f);
		const float R = 44.0f;
		TArray<FVector2f> Circle;
		for (int32 i = 0; i <= 36; ++i)
		{
			const float A = 2.0f * PI * i / 36.0f;
			Circle.Add(C + FVector2f(FMath::Cos(A), FMath::Sin(A)) * R);
		}
		P.Lines(Circle, LabelColor, 1.2f);
		const FRotator Att = Rov.GetActorRotation();
		const float Roll = FMath::DegreesToRadians(Att.Roll);
		const FVector2f Along(FMath::Cos(Roll), -FMath::Sin(Roll));
		const FVector2f Normal(FMath::Sin(Roll), FMath::Cos(Roll));
		const float Offset = FMath::Clamp(Att.Pitch * 2.0f, -R * 0.85f, R * 0.85f);	// nose up: the horizon drops
		const float Half = FMath::Sqrt(FMath::Max(R * R - Offset * Offset, 0.0f));
		P.Lines({ C + Normal * Offset - Along * Half, C + Normal * Offset + Along * Half }, Cyan, 2.0f);
		P.Lines({ C - FVector2f(22.0f, 0.0f), C - FVector2f(8.0f, 0.0f) }, TextColor, 2.0f);	// the vehicle, fixed
		P.Lines({ C + FVector2f(8.0f, 0.0f), C + FVector2f(22.0f, 0.0f) }, TextColor, 2.0f);
		P.Box(C - FVector2f(1.5f, 1.5f), FVector2f(3.0f, 3.0f), TextColor, 2);
		const FSlateFontInfo Mono = Font(TEXT("Mono"), 9);
		P.TextCentred(C.X, PanelAt.Y + 108.0f, FString::Printf(TEXT("P %+5.1f  R %+5.1f"), NoNegZero(Att.Pitch), NoNegZero(Att.Roll)), Mono, TextColor);
	}
	{
		// Thrusters: four horizontal (vectored) and the verticals, as a fraction of full thrust; amber at the limit.
		const FSlateFontInfo Small = Font(TEXT("Bold"), 8);
		P.Text(PanelAt + FVector2f(134.0f, 5.0f), TEXT("THRUST"), Small, LabelColor);
		const float Fractions[5] = { Rov.HorizontalThrust[0] / (Rov.HorizontalThrusterKN * 1000.0f), Rov.HorizontalThrust[1] / (Rov.HorizontalThrusterKN * 1000.0f),
			Rov.HorizontalThrust[2] / (Rov.HorizontalThrusterKN * 1000.0f), Rov.HorizontalThrust[3] / (Rov.HorizontalThrusterKN * 1000.0f), Rov.VerticalThrust / (Rov.VerticalThrusterKN * 1000.0f) };
		const TCHAR* Names[5] = { TEXT("H1"), TEXT("H2"), TEXT("H3"), TEXT("H4"), TEXT("V") };
		for (int32 i = 0; i < 5; ++i)
		{
			const float X = PanelAt.X + 136.0f + i * 31.0f;
			const float Top = PanelAt.Y + 22.0f, BarH = 84.0f, Mid = Top + BarH * 0.5f;
			P.Box(FVector2f(X, Top), FVector2f(16.0f, BarH), BackingDark, 1);
			const float F = FMath::Clamp(Fractions[i], -1.0f, 1.0f);
			const float Fill = FMath::Abs(F) * BarH * 0.5f;
			P.Box(FVector2f(X, F > 0.0f ? Mid - Fill : Mid), FVector2f(16.0f, Fill), FMath::Abs(F) > 0.9f ? Amber : Cyan, 2);
			P.Lines({ FVector2f(X - 2.0f, Mid), FVector2f(X + 18.0f, Mid) }, LabelColor, 1.0f);
			P.TextCentred(X + 8.0f, Top + BarH + 3.0f, Names[i], Small, LabelColor);
		}
	}

	// Prompt: alarms first, then what the LARS needs from the pilot.
	FString Prompt;
	FLinearColor PromptColor = Green;
	if (bDocked)
	{
		if (Lars && Lars->GetState() == ELarsState::AtDepth)
		{
			Prompt = Lars->bUseTms ? TEXT("DOCKED IN THE TMS  -  L: fly out") : TEXT("ROV IN THE WATER  -  L: release from the docking head");
		}
		else if (Lars)
		{
			Prompt = TEXT("ON THE LARS: ") + Lars->GetStateText();
			PromptColor = TextColor;
		}
	}
	else
	{
		const float MaxOut = Rov.TetherMaxLength / 100.0f;
		if (Lars && Lars->GetTensionKN() > Lars->SafeWorkingLoadKN)
		{
			Prompt = TEXT("UMBILICAL OVERLOAD  -  the cable is dragging the ROV");
			PromptColor = Red;
		}
		else if (FMath::Abs(Rov.TetherTurns) >= 3.0f)
		{
			Prompt = FString::Printf(TEXT("TURNS %+.1f  -  the umbilical is twisting: turn the other way"), Rov.TetherTurns);
			PromptColor = Amber;
		}
		else if (Altitude >= 0.0f && Altitude < 0.8f && !Rov.bAutoAltitude)
		{
			Prompt = TEXT("LOW ALTITUDE  -  close to the seabed");
			PromptColor = Amber;
		}
		else if (Lars && Lars->GetState() == ELarsState::Recovering)
		{
			const bool bSlack = !Lars->IsRecoveryLifting() && !Rov.IsDocked() && !Rov.IsDocking();
			const float OffM = float(FVector::Dist2D(Rov.GetActorLocation(), Lars->GetSheaveLocation()) / 100.0);
			Prompt = Lars->IsRecoveryHeld() ? FString::Printf(TEXT("RECOVERY ON HOLD  -  bring the ROV under the A-frame (%.1f m off)"), OffM)
				: bSlack ? FString::Printf(TEXT("RECOVERY  -  slack coming in: centre the ROV under the A-frame (%.1f m off)"), FVector::Dist2D(Rov.GetActorLocation(), Lars->GetSheaveLocation()) / 100.0) : FString(TEXT("RECOVERY  -  the winch is lifting the ROV, hands off"));
			PromptColor = Lars->IsRecoveryHeld() ? Amber : Green;
		}
		else if (bZone && ZoneDistance == 0.0)
		{
			const bool bArmIn = !Arm || !Arm->BaseMesh || Arm->IsStowed();
			Prompt = !bArmIn ? TEXT("IN POSITION  -  stow the arm first (B)")
				: Lars->bUseTms ? TEXT("UNDER THE TMS  -  L: dock") : TEXT("IN THE RECOVERY RING  -  L: call for recovery");
			PromptColor = bArmIn ? Green : Amber;
		}
		else if (Lars && Lars->IsGo() && Lars->GetWeatherWindowMinutes() > 0 && Lars->GetWeatherWindowMinutes() <= 6)
		{
			// The weather window is closing: recover while it is still GO (head for the ring now).
			Prompt = FString::Printf(TEXT("WEATHER WORSENING  -  NO-GO in ~%d min: head for the recovery ring"), Lars->GetWeatherWindowMinutes());
			PromptColor = Amber;
		}
		else if (bZone && ZoneDistance < 30.0)
		{
			const double Up = (Location.Z - ZoneCentre.Z) / 100.0;
			Prompt = FString::Printf(TEXT("%s %.0f m  -  follow %s on the compass%s"), Lars->bUseTms ? TEXT("TMS") : TEXT("RECOVERY RING"), ZoneDistance,
				Lars->bUseTms ? TEXT("TMS") : TEXT("RING"), FMath::Abs(Up) * 100.0 > ZoneHalfHeight ? *FString::Printf(TEXT(", %s %.0f m"), Up > 0.0 ? TEXT("down") : TEXT("up"), FMath::Abs(Up)) : TEXT(""));
			PromptColor = FLinearColor(1.0f, 0.85f, 0.2f);
		}
		else if (Lars && !Lars->bUseTms && MaxOut > 1.0f && Rov.TetherOutM > 0.97f * MaxOut && Lars->GetUmbilicalLengthM() >= Lars->UmbilicalOnDrum - 1.0)
		{
			Prompt = TEXT("UMBILICAL ALL OUT  -  the ROV is at the end of its reach");
			PromptColor = Amber;
		}
	}

	// Data strip: who, when, where, and the cable.
	const AVesselPawn* HomeShip = Cast<AVesselPawn>(Rov.HomeVessel);
	FString Left = FString::Printf(TEXT("ROV  %s   %s UTC   N %7.1f  E %7.1f"), HomeShip ? *ShortName(HomeShip->VesselName) : TEXT("free-flying"),
		*FDateTime::UtcNow().ToString(TEXT("%Y-%m-%d %H:%M:%S")), Location.X / 100.0, Location.Y / 100.0);
	if (!bDocked)
	{
		Left += FString::Printf(TEXT("   TURNS %+.1f   UMB %.0f/%.0f m"), NoNegZero(Rov.TetherTurns), Rov.TetherOutM, Rov.TetherMaxLength / 100.0f);
	}
	if (const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>())
	{
		const FVector Flow = Ocean->GetCurrentVelocity(Location, Ocean->GetOceanTime());
		if (Flow.Size2D() > 2.5)
		{
			Left += FString::Printf(TEXT("   CURRENT %.2f kn > %03.0f"), Flow.Size2D() / 51.444, Bearing(FVector::ZeroVector, Flow));
		}
	}
	const TCHAR* Camera = Rov.View == ARovPawn::ERovView::Jaw ? TEXT("JAW") : Rov.View == ARovPawn::ERovView::Chase ? TEXT("CHASE") : TEXT("PILOT");
	const FString Right = FString::Printf(TEXT("CAM %s   LAMPS %s   GAIN %.0f%%      I data+keys  N nav  O menu"), Camera,
		Rov.bLightsOn ? *FString::Printf(TEXT("%d/8"), Rov.LightLevel) : TEXT("OFF"), Rov.PilotGain * 100.0f);
	PaintBottom(P, Left, Right, Prompt, PromptColor);
}

// --- Ship: conning display and LARS console ------------------------------------------------------------------------------

void SConsoleOverlay::PaintLarsPanel(FPainter& P, const ALarsSystem& Lars, const FVector2f& At, float Width) const
{
	const ELarsState State = Lars.GetState();
	const ARovPawn* Rov = Lars.GetRov();
	const bool bRovOut = Rov && !Rov->IsDocked();
	const float H = 196.0f;
	P.Box(At, FVector2f(Width, H), Backing);
	P.Frame(At, FVector2f(Width, H), Dim);

	const FSlateFontInfo Title = Font(TEXT("Bold"), 11);
	const FSlateFontInfo Mono = Font(TEXT("Mono"), 10);
	const FSlateFontInfo Label = Font(TEXT("Bold"), 8);
	P.Text(At + FVector2f(10.0f, 6.0f), TEXT("LARS"), Title, LabelColor);
	const FLinearColor StateColor = (State == ELarsState::Overboarding && !Lars.IsGo()) || Lars.IsRecoveryHeld() ? Amber
		: State == ELarsState::Stowed || State == ELarsState::AtDepth ? Green : Cyan;
	FString StateText = Lars.GetStateText();
	const FSlateFontInfo StateFont = Font(TEXT("Bold"), 10);
	if (P.Width(StateText, StateFont) > Width - 70.0f)
	{
		while (StateText.Len() > 8 && P.Width(StateText + TEXT("..."), StateFont) > Width - 70.0f)
		{
			StateText.LeftChopInline(1);
		}
		StateText += TEXT("...");
	}
	P.Text(At + FVector2f(56.0f, 7.0f), StateText, StateFont, StateColor);

	float Y = At.Y + 30.0f;
	P.Text(FVector2f(At.X + 10.0f, Y), FString::Printf(TEXT("A-FRAME %+5.1f deg   UMBILICAL %6.1f / %.0f m"), Lars.GetAFrameAngle(), Lars.GetUmbilicalLengthM(), Lars.UmbilicalOnDrum), Mono, TextColor);
	Y += 18.0f;
	const FString DepthLabel = Lars.bUseTms ? TEXT("TMS DEPTH") : TEXT("END DEPTH");
	P.Text(FVector2f(At.X + 10.0f, Y), bRovOut && !Lars.bUseTms ? FString::Printf(TEXT("ROV DEPTH %6.1f m"), Rov->GetDepthM())
		: Lars.GetLiftPointDepthM() < 0.0 ? DepthLabel + (State == ELarsState::Stowed ? TEXT("  on deck") : TEXT("  in the air"))
		: FString::Printf(TEXT("%s %6.1f m"), *DepthLabel, Lars.GetLiftPointDepthM()), Mono, TextColor);
	Y += 22.0f;

	// Tension against the safe working load: the bar goes to 125 % of SWL, with the SWL marked.
	const double T = Lars.GetTensionKN();
	const double Swl = Lars.SafeWorkingLoadKN;
	P.Text(FVector2f(At.X + 10.0f, Y), FString::Printf(TEXT("TENSION %5.1f kN"), T), Mono, T > Swl ? Red : TextColor);
	const FVector2f BarAt(At.X + 150.0f, Y + 3.0f);
	const float BarW = Width - 162.0f;
	P.Box(BarAt, FVector2f(BarW, 11.0f), BackingDark, 1);
	const float Fill = float(FMath::Clamp(T / (1.25 * Swl), 0.0, 1.0)) * BarW;
	P.Box(BarAt, FVector2f(Fill, 11.0f), T > Swl ? Red : T > 0.7 * Swl ? Amber : Green, 2);
	const float SwlX = BarAt.X + BarW * 0.8f;
	P.Lines({ FVector2f(SwlX, BarAt.Y - 3.0f), FVector2f(SwlX, BarAt.Y + 14.0f) }, TextColor, 1.5f);
	P.Text(FVector2f(SwlX - 10.0f, BarAt.Y + 13.0f), TEXT("SWL"), Label, LabelColor);
	Y += 30.0f;

	// Heave compensation and weather limits as lamps; the reason under a NO-GO.
	P.Lamp(FVector2f(At.X + 10.0f, Y), FVector2f(110.0f, 22.0f), Lars.bHeaveCompensation ? TEXT("AHC ON  P") : TEXT("AHC OFF  P"), Lars.bHeaveCompensation, Green);
	P.Lamp(FVector2f(At.X + 128.0f, Y), FVector2f(110.0f, 22.0f), Lars.IsGo() ? TEXT("WEATHER GO") : TEXT("NO-GO"), true, Lars.IsGo() ? Green : Red);
	Y += 28.0f;
	if (!Lars.IsGo())
	{
		P.Text(FVector2f(At.X + 10.0f, Y), Lars.GetNoGoReason().Left(60), Font(TEXT("Regular"), 9), Red);
	}
	else if (bRovOut && !Lars.bUseTms && State == ELarsState::AtDepth)
	{
		const double D = Lars.GetRovDistanceToRecoveryZone();
		P.Text(FVector2f(At.X + 10.0f, Y), D == 0.0 ? FString(TEXT("ROV IN THE RECOVERY RING  -  K: recover")) : FString::Printf(TEXT("ROV %.0f m from the recovery ring"), D),
			Font(TEXT("Bold"), 9), D == 0.0 ? Green : FLinearColor(1.0f, 0.85f, 0.2f));
	}
	// Forecast (dynamic weather): how long the weather window stays open, or when it opens again.
	FString Why;
	const int32 Window = Lars.GetWeatherWindowMinutes(&Why);
	if (Window != -2)
	{
		const FString Forecast = Window < 0 ? FString::Printf(TEXT("FORECAST  %s for 30+ min"), Lars.IsGo() ? TEXT("GO") : TEXT("NO-GO"))
			: Lars.IsGo() ? FString::Printf(TEXT("FORECAST  NO-GO in ~%d min (%s)"), Window, *Why) : FString::Printf(TEXT("FORECAST  GO again in ~%d min"), Window);
		P.Text(FVector2f(At.X + 10.0f, Y + 16.0f), Forecast, Font(TEXT("Bold"), 9), Lars.IsGo() && (Window < 0 || Window > 6) ? Cyan : Amber);
	}
	P.Text(FVector2f(At.X + 10.0f, At.Y + H - 18.0f), TEXT("L launch   K recover   P heave comp.   Up/Down winch"), Font(TEXT("Regular"), 8), Dim);
}

void SConsoleOverlay::PaintVessel(FPainter& P, const AVesselPawn& Vessel, bool bLarsOperator) const
{
	const float W = P.Size.X, H = P.Size.Y;
	const UMarinePropulsionComponent* Prop = Vessel.Propulsion;
	const UDynamicPositioningComponent* Dp = Vessel.DynamicPositioning;
	const ALarsSystem* Lars = Vessel.GetLars();
	const float Heading = Prop ? Prop->GetHeadingDeg() : Vessel.GetActorRotation().Yaw;

	TArray<FBug> Bugs;
	if (Vessel.bAutopilot)
	{
		Bugs.Add({ Vessel.TargetHeading, TEXT("AP"), Cyan });
	}
	if (Dp && Dp->IsEngaged())
	{
		Bugs.Add({ Dp->GetTargetHeading(), TEXT("DP"), Cyan });
	}
	if (Lars && Lars->GetRov() && !Lars->GetRov()->IsDocked())
	{
		Bugs.Add({ Bearing(Vessel.GetActorLocation(), Lars->GetRov()->GetActorLocation()), TEXT("ROV"), Amber });
	}
	P.HeadingTape(W * 0.5f, 14.0f, 620.0f, Heading, Bugs);

	float Y = 10.0f;
	if (!bLarsOperator && Prop)
	{
		// Conning: speed and the echo sounder large, rate of turn under them.
		const float Depth = Vessel.Seabed.IsValid() ? Vessel.Seabed->GetDepthAt(FVector2D(Vessel.GetActorLocation())) : -1.0f;
		P.Box(FVector2f(12.0f, Y), FVector2f(300.0f, 128.0f), Backing);
		P.BigReading(FVector2f(24.0f, Y + 6.0f), TEXT("SPEED"), FString::Printf(TEXT("%5.1f kn"), Prop->GetSpeedKnots()), TextColor);
		P.BigReading(FVector2f(24.0f, Y + 64.0f), TEXT("DEPTH (ECHO SOUNDER)"), Depth >= 0.0f ? FString::Printf(TEXT("%5.1f m"), Depth) : FString(TEXT("  --.- m")), TextColor);
		P.TextRight(300.0f, Y + 44.0f, FString::Printf(TEXT("ROT %+.1f deg/s"), NoNegZero(Prop->GetYawRateDeg())), Font(TEXT("Mono"), 9), LabelColor);
		Y += 140.0f;
		P.Lamp(FVector2f(12.0f, Y), FVector2f(140.0f, 24.0f), TEXT("AUTOPILOT  H"), Vessel.bAutopilot, Green);
		P.Lamp(FVector2f(160.0f, Y), FVector2f(140.0f, 24.0f), TEXT("DP  G"), Dp && Dp->IsEngaged(), Green);
		Y += 30.0f;
		if (Dp && Dp->IsEngaged())
		{
			P.Text(FVector2f(14.0f, Y), FString::Printf(TEXT("DP  off station %.1f m   heading err %+.1f"), Dp->GetPositionErrorM(), Dp->GetHeadingErrorDeg()),
				Font(TEXT("Mono"), 10), Dp->GetPositionErrorM() < 3.0f ? Green : Amber);
			Y += 20.0f;
		}
		Y += 8.0f;

		// Throttle lever and rudder angle, bottom left.
		const FVector2f PanelAt(12.0f, H - StripHeight - 12.0f - 110.0f);
		P.Box(PanelAt, FVector2f(296.0f, 110.0f), Backing);
		const FSlateFontInfo Small = Font(TEXT("Bold"), 8);
		const FSlateFontInfo Mono = Font(TEXT("Mono"), 10);
		P.Text(PanelAt + FVector2f(10.0f, 6.0f), TEXT("THROTTLE"), Small, LabelColor);
		const float Throttle = FMath::Clamp(Prop->GetThrottle(), -1.0f, 1.0f);
		const FVector2f TAt = PanelAt + FVector2f(24.0f, 22.0f);
		P.Box(TAt, FVector2f(18.0f, 70.0f), BackingDark, 1);
		const float TFill = FMath::Abs(Throttle) * 35.0f;
		P.Box(FVector2f(TAt.X, Throttle > 0.0f ? TAt.Y + 35.0f - TFill : TAt.Y + 35.0f), FVector2f(18.0f, TFill), Cyan, 2);
		P.Lines({ FVector2f(TAt.X - 3.0f, TAt.Y + 35.0f), FVector2f(TAt.X + 21.0f, TAt.Y + 35.0f) }, LabelColor, 1.0f);
		P.Text(TAt + FVector2f(26.0f, 26.0f), FString::Printf(TEXT("%+4.0f%%"), Throttle * 100.0f), Mono, TextColor);

		P.Text(PanelAt + FVector2f(130.0f, 6.0f), TEXT("RUDDER"), Small, LabelColor);
		const float Rudder = Prop->GetRudderAngleDeg();
		const FVector2f RAt = PanelAt + FVector2f(130.0f, 40.0f);
		const float RW = 150.0f;
		P.Box(RAt, FVector2f(RW, 14.0f), BackingDark, 1);
		const float RFill = FMath::Clamp(Rudder / FMath::Max(Prop->MaxRudderAngle, 1.0f), -1.0f, 1.0f) * RW * 0.5f;
		P.Box(FVector2f(RFill > 0.0f ? RAt.X + RW * 0.5f : RAt.X + RW * 0.5f + RFill, RAt.Y), FVector2f(FMath::Abs(RFill), 14.0f), Rudder > 0.0f ? Green : Red, 2);
		P.Lines({ FVector2f(RAt.X + RW * 0.5f, RAt.Y - 3.0f), FVector2f(RAt.X + RW * 0.5f, RAt.Y + 17.0f) }, LabelColor, 1.0f);
		P.Text(FVector2f(RAt.X, RAt.Y + 20.0f), TEXT("PORT"), Small, Red);
		P.TextRight(RAt.X + RW, RAt.Y + 20.0f, TEXT("STBD"), Small, Green);
		P.TextCentred(RAt.X + RW * 0.5f, RAt.Y + 34.0f, FString::Printf(TEXT("%+5.1f deg"), Rudder), Mono, TextColor);
	}
	else
	{
		P.Lamp(FVector2f(12.0f, Y), FVector2f(288.0f, 24.0f), TEXT("LARS OPERATOR  -  Tab: leave"), true, Cyan);
		Y += 34.0f;
	}
	if (Lars)
	{
		PaintLarsPanel(P, *Lars, FVector2f(12.0f, Y), 380.0f);
	}

	// Prompt from the LARS: what the operator (or the helm, playing alone) does next.
	FString Prompt;
	FLinearColor PromptColor = Green;
	if (Lars)
	{
		const ARovPawn* Rov = Lars->GetRov();
		const ELarsState State = Lars->GetState();
		if (!Lars->IsGo() && (State == ELarsState::Stowed || State == ELarsState::Overboarding || State == ELarsState::Recovering))
		{
			const int32 Opens = Lars->GetWeatherWindowMinutes();
			Prompt = Opens > 0 ? FString::Printf(TEXT("NO-GO  -  weather window opens in ~%d min"), Opens) : FString(TEXT("NO-GO  -  outside the weather limits"));
			PromptColor = Red;
		}
		else if (Lars->GetTensionKN() > Lars->SafeWorkingLoadKN)
		{
			Prompt = TEXT("UMBILICAL OVERLOAD  -  stop the ship, pay out");
			PromptColor = Red;
		}
		else if (State != ELarsState::Stowed && Prop && !bLarsOperator && FMath::Abs(Prop->GetSpeedKnots()) > 0.8f * Vessel.RovDeployedMaxKn)
		{
			Prompt = FString::Printf(TEXT("ROV DEPLOYED  -  speed limited to %.0f kn"), Vessel.RovDeployedMaxKn);
			PromptColor = Amber;
		}
		else if (Rov && !Rov->IsDocked() && Lars->IsGo() && Lars->GetWeatherWindowMinutes() > 0 && Lars->GetWeatherWindowMinutes() <= 6)
		{
			Prompt = FString::Printf(TEXT("WEATHER WORSENING  -  NO-GO in ~%d min: recover the ROV"), Lars->GetWeatherWindowMinutes());
			PromptColor = Amber;
		}
		else if (State == ELarsState::Stowed && Rov && Rov->IsDocked())
		{
			Prompt = TEXT("ROV ON DECK  -  L: launch");
		}
		else if (State == ELarsState::AtDepth && Rov && Rov->IsDocked())
		{
			Prompt = Lars->bUseTms ? TEXT("TMS AT DEPTH  -  ROV pilot (Tab): L to fly out") : TEXT("ROV IN THE WATER  -  Tab to the ROV, L to release");
		}
		else if (State == ELarsState::AtDepth && Rov && !Lars->bUseTms)
		{
			// ROV work is done with the ship on DP: adrift, the ship (and the ring under its A-frame) wanders off and drags
			// the umbilical. Measured without DP: ~0.25 m/s of drift in the default weather.
			if (Lars->IsRovInRecoveryZone())
			{
				Prompt = TEXT("ROV IN THE RECOVERY RING  -  K: recover");
			}
			else if (Dp && !Dp->IsEngaged())
			{
				Prompt = bLarsOperator ? TEXT("ROV IN THE WATER, SHIP ADRIFT  -  ask the bridge for DP") : TEXT("ROV IN THE WATER, SHIP ADRIFT  -  G: DP holds the ship still");
				PromptColor = Amber;
			}
			else
			{
				Prompt = TEXT("ROV FLYING  -  recovery once it is in the ring under the A-frame");
				PromptColor = TextColor;
			}
		}
		else if (State == ELarsState::Recovering && Lars->IsRecoveryHeld())
		{
			Prompt = Lars->IsRecoveryLifting() ? TEXT("RECOVERY ON HOLD  -  the ROV left the ring")
				: TEXT("RECOVERY ON HOLD  -  waiting for the ROV under the A-frame (2 m); lifting anyway in 15 s");
			PromptColor = Amber;
		}
	}

	FString Left = ShortName(Vessel.VesselName) + FString::Printf(TEXT("   %s UTC   N %7.1f  E %7.1f"), *FDateTime::UtcNow().ToString(TEXT("%Y-%m-%d %H:%M:%S")),
		Vessel.GetActorLocation().X / 100.0, Vessel.GetActorLocation().Y / 100.0);
	if (const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>())
	{
		const FSeaState& Sea = Ocean->GetSeaState();
		const FVector Flow = Ocean->GetCurrentVelocity(Vessel.GetActorLocation() - FVector(0.0, 0.0, 300.0), Ocean->GetOceanTime());
		// Changing weather: the trend over the next 5 minutes, as a forecast reads ("rising", "easing").
		FString Trend;
		if (Ocean->WeatherOutlook.Num() >= 5)
		{
			const float Delta = Ocean->WeatherOutlook[4].WindKn - Ocean->GetMeanWindKn();
			Trend = Delta > 1.5f ? TEXT(" rising") : Delta < -1.5f ? TEXT(" easing") : TEXT(" steady");
		}
		Left += FString::Printf(TEXT("   SEA Hs %.1f m   WIND %.0f kn%s from %03.0f   CURRENT %.2f kn > %03.0f"), Ocean->GetSignificantWaveHeight(),
			Ocean->GetMeanWindKn(), *Trend, Wrap360(Sea.WindFromDeg), Flow.Size2D() / 51.444, Bearing(FVector::ZeroVector, Flow));
		// Real weather: where it comes from, the temperatures, and the source (Open-Meteo's terms ask for the credit).
		for (TActorIterator<AOceanSurface> It(World.Get()); It; ++It)
		{
			const FRealWeatherInfo& Real = It->GetRealWeather();
			if (Real.bActive)
			{
				// The place without its "(off ...)" note: the strip is one line and the key hints share it.
				FString Place = Real.Place;
				int32 Paren = INDEX_NONE;
				if (Place.FindChar(TCHAR('('), Paren) && Paren > 0)
				{
					Place = Place.Left(Paren).TrimEnd();
				}
				Left += FString::Printf(TEXT("   REAL %s  air %s  water %s  Open-Meteo.com"), *Place,
					FMath::IsFinite(Real.AirC) ? *FString::Printf(TEXT("%.0f C"), Real.AirC) : TEXT("-"),
					FMath::IsFinite(Real.WaterC) ? *FString::Printf(TEXT("%.1f C"), Real.WaterC) : TEXT("-"));
			}
			break;
		}
	}
	PaintBottom(P, Left, TEXT("I data+keys  N nav  O menu  Tab next"), Prompt, PromptColor);
}
