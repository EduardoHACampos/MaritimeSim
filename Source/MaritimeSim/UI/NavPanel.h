// MaritimeSim - navigation display: forward sonar picture and USBL position plot.

#pragma once

#include "CoreMinimal.h"
#include "Widgets/SLeafWidget.h"
#include "Styling/SlateBrush.h"

class ARovPawn;

/**
 * Bottom-right panel, as on an ROV pilot's second screen:
 *  - left, the forward-looking sonar: the wedge picture with range rings and bearing lines;
 *  - right, the USBL plot: north up, the ship in the middle, the ROV's acoustic fixes as a trail of dots (red =
 *    flagged outlier), range rings.
 * It shows the ROV the local player flies, or, from the ship, the ROV on its LARS. Drawn directly in OnPaint
 * (lines, boxes, text and one texture): no widget tree to rebuild every frame.
 */
class SNavPanel : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SNavPanel) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UWorld>, World)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(Width, Height); }

	/** The ROV whose sensors the local player sees (own ROV, or the ship's), or null. */
	static ARovPawn* FindRov(const UWorld* World);

	static constexpr float Width = 600.0f;
	static constexpr float Height = 236.0f;

private:
	TWeakObjectPtr<UWorld> World;
	mutable FSlateBrush SonarBrush;
};
