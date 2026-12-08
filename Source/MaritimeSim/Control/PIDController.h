// MaritimeSim - PID controller, the workhorse of autopilots.

#pragma once

#include "CoreMinimal.h"
#include "PIDController.generated.h"

/**
 * PID controller: turns an error (how far we are from where we want to be) into a command.
 *
 *   output = Kp * error  +  Ki * integral(error)  +  Kd * d(error)/dt
 *
 *  - P (proportional): push harder the further away we are. Alone, it tends to overshoot and oscillate.
 *  - I (integral): remembers error that persists over time (a constant current or wind pushing the ship
 *    off course) and slowly adds command until it is cancelled. Alone, it is slow and causes overshoot.
 *  - D (derivative): reacts to how fast the error is changing, like a brake that stops the overshoot.
 *
 * The same structure steers ship autopilots, ROV depth/heading hold, drone attitude, cruise control,
 * thermostats... Tuning = choosing Kp, Ki, Kd for the system being controlled.
 *
 * Two details that separate a textbook PID from one that works in practice:
 *  - derivative on measurement: the caller passes the rate of change it measured (e.g. yaw rate from a gyro)
 *    instead of differentiating the error, so a sudden change of setpoint doesn't cause a "kick";
 *  - anti-windup: while the output is saturated (rudder hard over) the integral stops growing, otherwise it
 *    would build up a huge value and overshoot badly once the output can move again.
 */
USTRUCT(BlueprintType)
struct FPIDController
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PID")
	float Kp = 0.05f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PID")
	float Ki = 0.002f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PID")
	float Kd = 0.6f;

	/** The output is clamped to [-OutputLimit, OutputLimit] (e.g. rudder from -1 to 1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PID", meta = (ClampMin = "0.0"))
	float OutputLimit = 1.0f;

	/** Cap on the accumulated integral, a second safety net against windup. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PID", meta = (ClampMin = "0.0"))
	float IntegralLimit = 200.0f;

	/**
	 * @param Error      setpoint - measurement
	 * @param ErrorRate  d(error)/dt, measured (for a fixed setpoint: minus the measured rate)
	 * @param DeltaTime  seconds since the last update
	 */
	float Update(float Error, float ErrorRate, float DeltaTime)
	{
		if (DeltaTime <= 0.0f)
		{
			return 0.0f;
		}

		const float Unclamped = Kp * Error + Ki * Integral + Kd * ErrorRate;

		// Anti-windup: integrate only while not saturated, or when the error would pull the output back.
		if (FMath::Abs(Unclamped) < OutputLimit || FMath::Sign(Error) != FMath::Sign(Unclamped))
		{
			Integral = FMath::Clamp(Integral + Error * DeltaTime, -IntegralLimit, IntegralLimit);
		}

		return FMath::Clamp(Kp * Error + Ki * Integral + Kd * ErrorRate, -OutputLimit, OutputLimit);
	}

	/** Forget the past (call when engaging the controller or changing the setpoint a lot). */
	void Reset() { Integral = 0.0f; }

private:
	float Integral = 0.0f;
};
