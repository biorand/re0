using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

[Flags]
public enum BotKeys
{
    None = 0,
    Forward = 1 << 0,
    Back = 1 << 1,
    TurnLeft = 1 << 2,
    TurnRight = 1 << 3,
    Interact = 1 << 4,
    Cancel = 1 << 5,
    Run = 1 << 6,
}

public enum SteerKind
{
    Idle,
    Straight,
    Curve,
    TurnInPlace,
    QuickTurn,
}

public readonly record struct SteerCommand(BotKeys Keys, int Frames, SteerKind Kind = SteerKind.Straight, int HoldFrames = 0)
{
    public static SteerCommand Idle { get; } = new(BotKeys.None, 0, SteerKind.Idle);

    public bool IsIdle => Keys == BotKeys.None;

    public int KeyFrames => HoldFrames > 0 ? HoldFrames : Frames;
}

public sealed record MovementModel
{
    public float WalkSpeed { get; init; } = 1.567f;
    public float RunSpeed { get; init; } = 4.443f;
    public float WalkCurveSpeed { get; init; } = 1.532f;
    public float RunCurveSpeed { get; init; } = 3.623f;
    public float BackSpeed { get; init; } = 0.32f;
    public float TurnRateDeg { get; init; } = 2.571f;
    public float WalkTurnRateDeg { get; init; } = 1.667f;
    public float RunTurnRateDeg { get; init; } = 2.5f;
    public int TurnWindUpFrames { get; init; } = 3;
    public int QuickTurnFrames { get; init; } = 46;
    public int QuickTurnHoldFrames { get; init; } = 4;

    public float CurveSpeed(bool run) => run ? RunCurveSpeed : WalkCurveSpeed;

    public float CurveTurnRateDeg(bool run) => run ? RunTurnRateDeg : WalkTurnRateDeg;

    public float TurnRadius(bool run) => CurveSpeed(run) / TankSteering.ToRad(CurveTurnRateDeg(run));
}

public static class TankSteering
{
    public static MovementModel Model { get; } = new();

    public const float QuickTurnAboveDeg = 120f;
    public const float CurveBelowDeg = 60f;
    public const float AlignedBelowDeg = 1.5f;
    public const int MaxStraightFrames = 30;
    public const int MaxCurveFrames = 12;
    public const int MaxTurnFrames = 40;

    public static Vector2 Forward(float yawRad) => new(MathF.Sin(yawRad), MathF.Cos(yawRad));

    public static float HeadingTo(Vector2 from, Vector2 to) => MathF.Atan2(to.X - from.X, to.Y - from.Y);

    public static float WrapRad(float angle)
    {
        angle %= MathF.Tau;
        if (angle > MathF.PI)
            angle -= MathF.Tau;
        else if (angle <= -MathF.PI)
            angle += MathF.Tau;
        return angle;
    }

    public static float ToDeg(float rad) => rad * 180f / MathF.PI;

    public static float ToRad(float deg) => deg * MathF.PI / 180f;

    public static BotKeys TurnToward(float errorRad) => errorRad > 0 ? BotKeys.TurnLeft : BotKeys.TurnRight;

    public static bool IsTurning(BotKeys keys) => (keys & (BotKeys.TurnLeft | BotKeys.TurnRight)) != 0;

    public static bool IsMoving(BotKeys keys) => (keys & (BotKeys.Forward | BotKeys.Back)) != 0;

    public static SteerCommand Face(float yawRad, float desiredRad, MovementModel model, BotKeys previous = BotKeys.None, float toleranceDeg = 6f)
    {
        float error = WrapRad(desiredRad - yawRad);
        float errorDeg = MathF.Abs(ToDeg(error));
        if (errorDeg <= toleranceDeg)
            return SteerCommand.Idle;
        return TurnInPlace(error, model, previous);
    }

    public static SteerCommand Steer(Vector2 position, float yawRad, Vector2 target, float arriveRadius, MovementModel model,
        bool allowRun = true, BotKeys previous = BotKeys.None)
    {
        float distance = Vector2.Distance(position, target);
        if (distance <= arriveRadius)
            return SteerCommand.Idle;
        float error = WrapRad(HeadingTo(position, target) - yawRad);
        float errorDeg = MathF.Abs(ToDeg(error));

        if (errorDeg > QuickTurnAboveDeg && (previous & BotKeys.Forward) == 0 && distance > arriveRadius + model.WalkSpeed * 4)
            return new SteerCommand(BotKeys.Back | BotKeys.Run, model.QuickTurnFrames, SteerKind.QuickTurn, model.QuickTurnHoldFrames);

        if (errorDeg > AlignedBelowDeg)
        {
            if (errorDeg < CurveBelowDeg)
            {
                foreach (bool run in allowRun ? [true, false] : new[] { false })
                {
                    if (!CanCurve(distance, errorDeg, model.TurnRadius(run)))
                        continue;
                    int frames = Math.Clamp((int)MathF.Round(Math.Min(errorDeg / model.CurveTurnRateDeg(run), distance / model.CurveSpeed(run))), 1, MaxCurveFrames);
                    var keys = BotKeys.Forward | TurnToward(error) | (run ? BotKeys.Run : BotKeys.None);
                    return new SteerCommand(keys, frames, SteerKind.Curve);
                }
            }
            return TurnInPlace(error, model, previous);
        }

        bool running = allowRun && distance - arriveRadius > model.RunSpeed * 6;
        float straightSpeed = running ? model.RunSpeed : model.WalkSpeed;
        int straightFrames = Math.Clamp((int)MathF.Ceiling((distance - arriveRadius * 0.5f) / straightSpeed), 2, MaxStraightFrames);
        return new SteerCommand(BotKeys.Forward | (running ? BotKeys.Run : BotKeys.None), straightFrames, SteerKind.Straight);
    }

    public static bool CanCurve(float distance, float errorDeg, float radius) =>
        distance >= 2f * radius * MathF.Sin(ToRad(errorDeg)) * 1.15f;

    private static SteerCommand TurnInPlace(float error, MovementModel model, BotKeys previous)
    {
        float errorDeg = MathF.Abs(ToDeg(error));
        int windUp = IsTurning(previous) || IsMoving(previous) ? 0 : model.TurnWindUpFrames;
        int frames = Math.Clamp((int)MathF.Round(errorDeg / model.TurnRateDeg) + windUp, 1, MaxTurnFrames);
        return new SteerCommand(TurnToward(error), frames, SteerKind.TurnInPlace);
    }
}
