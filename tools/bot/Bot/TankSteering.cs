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
}

public readonly record struct SteerCommand(BotKeys Keys, int Frames)
{
    public static SteerCommand Idle { get; } = new(BotKeys.None, 0);

    public bool IsIdle => Keys == BotKeys.None;
}

public static class TankSteering
{
    public const float TurnRateDegPerFrame = 2.25f;
    public const float WalkSpeedPerFrame = 1.6f;
    public const float TurnInPlaceAboveDeg = 40f;
    public const float AlignedBelowDeg = 8f;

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

    public static SteerCommand Face(float yawRad, float desiredRad, float toleranceDeg = 6f)
    {
        float error = WrapRad(desiredRad - yawRad);
        float errorDeg = MathF.Abs(ToDeg(error));
        if (errorDeg <= toleranceDeg)
            return SteerCommand.Idle;
        int frames = Math.Clamp((int)MathF.Round(errorDeg / TurnRateDegPerFrame), 1, 16);
        return new SteerCommand(TurnToward(error), frames);
    }

    public static SteerCommand Steer(Vector2 position, float yawRad, Vector2 target, float arriveRadius)
    {
        float distance = Vector2.Distance(position, target);
        if (distance <= arriveRadius)
            return SteerCommand.Idle;
        float error = WrapRad(HeadingTo(position, target) - yawRad);
        float errorDeg = MathF.Abs(ToDeg(error));
        if (errorDeg > TurnInPlaceAboveDeg)
        {
            int frames = Math.Clamp((int)MathF.Round(errorDeg / TurnRateDegPerFrame), 1, 12);
            return new SteerCommand(TurnToward(error), frames);
        }
        if (errorDeg > AlignedBelowDeg)
        {
            int frames = Math.Clamp((int)MathF.Round(errorDeg / TurnRateDegPerFrame), 1, 4);
            return new SteerCommand(BotKeys.Forward | TurnToward(error), frames);
        }
        int walkFrames = Math.Clamp((int)MathF.Ceiling(distance / WalkSpeedPerFrame), 2, 8);
        return new SteerCommand(BotKeys.Forward, walkFrames);
    }
}
