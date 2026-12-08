// MaritimeSim - the on-screen readouts: where vehicles write their lines, and the panel that draws them.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Widgets/SLeafWidget.h"
#include "MaritimeHud.generated.h"

struct FMaritimeHudLine
{
	int32 Key = 0;
	FColor Color = FColor::White;
	FString Text;
	double Expires = 0.0;	// world real time; messages only
};

/**
 * The vehicle on this machine writes its readouts here every frame, one line per key (depth, heading, LARS
 * state...), and anything can post a message that stays a few seconds. SMaritimeHud draws them in a panel.
 *
 * It replaces the engine's debug text (GEngine->AddOnScreenDebugMessage), which was a quick way to get numbers
 * on screen but is global (two play windows in one process share it), unstyled, and stripped from shipping
 * builds. Same call shape, so the vehicles' code only changed the function name.
 */
UCLASS()
class MARITIMESIM_API UMaritimeHudSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/**
	 * Duration 0: a readout line for this frame (write it again next frame to keep it). Duration > 0: a message
	 * that stays that many seconds; the same key replaces the previous message, key -1 always adds one.
	 */
	static void Line(const UObject* WorldContext, int32 Key, float Duration, const FColor& Color, const FString& Text);

	/** This frame's readouts, top line first (the last one written is the top one, as the debug text did). */
	void GetReadouts(TArray<FMaritimeHudLine>& Out) const;

	/** Messages still on, newest first. */
	void GetMessages(TArray<FMaritimeHudLine>& Out);

	/**
	 * What is on screen (I cycles):
	 *  Console  the operator's screen (UI/ConsoleOverlay): pilot video overlay, conning display or LARS panel;
	 *  Data     every readout line and the keys, as a text panel (the engineering page);
	 *  Off      only the messages.
	 */
	enum class EDetail : uint8 { Console, Data, Off };
	EDetail Detail = EDetail::Console;
	void CycleDetail();

	bool bVisible = true;

	/** Sonar + USBL display (N toggles it). */
	bool bNavPanel = true;

private:
	TArray<FMaritimeHudLine> Readouts;
	uint64 ReadoutFrame = 0;
	TArray<FMaritimeHudLine> Messages;
};

/** The data page (I): messages on top, then every readout line of the vehicle on a translucent background, top left. */
class SMaritimeHud : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SMaritimeHud) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UWorld>, World)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1100.0, 700.0); }

private:
	TWeakObjectPtr<UWorld> World;
};
