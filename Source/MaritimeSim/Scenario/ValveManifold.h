// MaritimeSim - a subsea manifold with a quarter-turn valve the ROV's manipulator can operate.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ValveManifold.generated.h"

class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class ARovPawn;

/**
 * A small subsea structure of the kind ROVs work on every day: a frame on the seabed with an ROV panel and a
 * quarter-turn ball valve (ISO 13628-8 / API 17H style ROV interface: a T-handle on a stem, 90 deg from closed to
 * open, with an open/closed indicator).
 *
 * Operating it like a real ROV pilot: bring the open jaw around the T-handle, close it (the valve is now "in the
 * jaw"), and turn the wrist (wrist rotate) to turn the valve. The stem must line up with the wrist's axis, which is
 * why the manifold is placed for the arm's working pose. Opening the jaw lets go.
 *
 * Server runs the logic (which ROV holds it, the angle); the angle is replicated for everybody's picture.
 */
UCLASS()
class MARITIMESIM_API AValveManifold : public AActor
{
	GENERATED_BODY()

public:
	AValveManifold();

	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/**
	 * Places the structure: the T-handle at HandleLocation, the stem along StemAxis (unit, pointing from the panel
	 * out toward the ROV), standing on the seabed at SeabedZ (world cm).
	 */
	void Configure(const FVector& HandleLocation, const FVector& StemAxis, double SeabedZ);

	/** Valve position: 0 = closed, 90 = fully open (deg). */
	float GetValveAngle() const { return ValveAngle; }
	bool IsOpen() const { return ValveAngle >= 88.0f; }

	/** Some ROV holds the T-handle in its jaw. */
	bool IsGrabbed() const { return bGrabbed; }
	const ARovPawn* GetHolder() const { return Holder.Get(); }

	FVector GetHandleLocation() const;

	/** How close the finger tips must be to the T-handle's centre to take it when the jaw closes (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Valve", meta = (ClampMin = "2.0"))
	float GrabRadiusCm = 20.0f;

protected:
	virtual void BeginPlay() override;

private:
	UStaticMeshComponent* AddPart(const TCHAR* Name, USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& SizeCm, const FLinearColor& Color, bool bCollide);
	void ApplyLayout();
	void UpdateVisuals();

	UFUNCTION()
	void OnRep_Valve();

	UFUNCTION()
	void OnRep_Layout() { ApplyLayout(); }

	// Placement (replicated so every machine builds the same structure).
	UPROPERTY(ReplicatedUsing = OnRep_Layout)
	FVector HandleAt = FVector::ZeroVector;

	UPROPERTY(ReplicatedUsing = OnRep_Layout)
	FVector StemDirection = FVector::BackwardVector;

	UPROPERTY(ReplicatedUsing = OnRep_Layout)
	float FloorZ = 0.0f;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> Parts;
	TArray<FLinearColor> PartColors;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> Indicator;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> Mudmat;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> ShapeMaterial;

	UPROPERTY(ReplicatedUsing = OnRep_Valve)
	float ValveAngle = 0.0f;

	UPROPERTY(ReplicatedUsing = OnRep_Valve)
	bool bGrabbed = false;

	UPROPERTY(VisibleAnywhere, Category = "Valve")
	TObjectPtr<USceneComponent> Root;

	/** Turns with the valve (roll about the stem). */
	UPROPERTY(VisibleAnywhere, Category = "Valve")
	TObjectPtr<USceneComponent> Handle;

	UPROPERTY(VisibleAnywhere, Category = "Valve")
	TObjectPtr<USceneComponent> Structure;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> Legs;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> IndicatorMID;

	TWeakObjectPtr<ARovPawn> Holder;
	float LastWristAngle = 0.0f;
	TMap<TWeakObjectPtr<ARovPawn>, float> LastJawOpening;
};
