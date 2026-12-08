// MaritimeSim - the operators' screens: the ROV pilot's video overlay, the ship's conning display, the LARS console.

#pragma once

#include "CoreMinimal.h"
#include "Widgets/SLeafWidget.h"

class ARovPawn;
class AVesselPawn;
class ALarsSystem;

/**
 * Drawn over the camera picture and laid out like the real screens, instead of a list of numbers:
 *  - ROV pilot (and the arm co-pilot): the video overlay of a work-class ROV. A heading tape across the top (with
 *    the auto-heading target and the bearings to the ship and to the recovery ring), depth and altitude in large
 *    figures top left, the auto functions as lit buttons below them, attitude and thruster bars bottom left, and a
 *    one-line data strip along the bottom (vessel, date and time, position, turns, umbilical, camera, lamps), the line a
 *    survey overlay burns into the recorded video.
 *  - At the ship's helm: a conning display (heading tape, speed, echo sounder, autopilot and DP, throttle and rudder)
 *    and the LARS panel (state, A-frame, umbilical, tension against the safe working load, heave compensation, weather).
 *  - LARS operator: the LARS panel and the bottom strip.
 * The centre of the picture stays clear: that is where the pilot looks. One prompt line above the strip says what
 * to do next (release, the recovery ring, alarms), with the last messages above it. Every number and every key is
 * still on the data page (I).
 */
class SConsoleOverlay : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SConsoleOverlay) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UWorld>, World)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920.0, 1080.0); }

	/** Height of the data strip along the bottom: the panels in the corners sit above it. */
	static constexpr float StripHeight = 30.0f;

	/** The prompt the overlay shows now (for tests: what a player would read). */
	static FString GetLastPrompt();

private:
	struct FPainter;
	void PaintRov(FPainter& P, const ARovPawn& Rov, bool bCoPilot) const;
	void PaintVessel(FPainter& P, const AVesselPawn& Vessel, bool bLarsOperator) const;
	void PaintLarsPanel(FPainter& P, const ALarsSystem& Lars, const FVector2f& At, float Width) const;
	void PaintBottom(FPainter& P, const FString& Left, const FString& Right, const FString& Prompt, const FLinearColor& PromptColor) const;

	TWeakObjectPtr<UWorld> World;
};
