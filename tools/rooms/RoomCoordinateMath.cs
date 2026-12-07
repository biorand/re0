using System.Numerics;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

/// <summary>
/// Coordinate projection, entry facing, and provisional camera orientation helpers for top-down room SVGs.
/// </summary>
public static class RoomCoordinateMath
{
    /// <summary>
    /// Converts a room-local world <c>(X, Z)</c> point to unscaled top-down SVG coordinates
    /// (<c>+X</c> right, <c>+Z</c> down; non-mirrored view looking down <c>-Y</c>).
    /// </summary>
    public static Vector2 WorldToSvgXZ(float worldX, float worldZ) => new(worldX, worldZ);

    /// <summary>
    /// Computes the horizontal forward unit vector <c>(dx, dz) = (sin h, cos h)</c> and normalized display angle
    /// in degrees for an entry spawn point (<c>0° = +Z</c>, <c>+90° = +X</c>, <c>±180° = -Z</c>, <c>-90° = -X</c>).
    /// </summary>
    public static bool TryGetEntryForwardXZ(RoomEntryData entry, out float dx, out float dz, out float headingDeg)
    {
        ArgumentNullException.ThrowIfNull(entry);

        float rad;
        if (entry.Heading.HasValue && float.IsFinite(entry.Heading.Value))
        {
            rad = entry.Heading.Value;
        }
        else if (entry.HeadingDeg.HasValue && float.IsFinite(entry.HeadingDeg.Value))
        {
            rad = entry.HeadingDeg.Value * (MathF.PI / 180f);
        }
        else if (entry.Rot is { Length: >= 2 } && float.IsFinite(entry.Rot[1]))
        {
            rad = -entry.Rot[1];
        }
        else
        {
            dx = 0f;
            dz = 0f;
            headingDeg = 0f;
            return false;
        }

        dx = MathF.Sin(rad);
        dz = MathF.Cos(rad);

        var rawDeg = entry.HeadingDeg is float d && float.IsFinite(d)
            ? d
            : rad * (180f / MathF.PI);
        headingDeg = NormalizeDisplayDegrees(rawDeg);
        return true;
    }

    /// <summary>
    /// Returns true for known placeholder/dummy camera cuts such as <c>[100, 100, -100], dist = 24</c>
    /// or uninitialized zero cameras <c>[0, 0, 0], rot = [0, 0, 0]</c>.
    /// </summary>
    public static bool IsDummyCamera(RoomCameraData cam)
    {
        ArgumentNullException.ThrowIfNull(cam);
        if (cam.Pos is not { Length: >= 3 })
            return true;

        var isSentinelPos =
            MathF.Abs(cam.Pos[0] - 100f) < 0.01f &&
            MathF.Abs(cam.Pos[1] - 100f) < 0.01f &&
            MathF.Abs(cam.Pos[2] + 100f) < 0.01f &&
            MathF.Abs(cam.Dist - 24f) < 0.01f;
        if (isSentinelPos)
            return true;

        var isZeroPos =
            MathF.Abs(cam.Pos[0]) < 0.001f &&
            MathF.Abs(cam.Pos[1]) < 0.001f &&
            MathF.Abs(cam.Pos[2]) < 0.001f;
        var isZeroRot =
            cam.Rot is { Length: >= 3 } &&
            MathF.Abs(cam.Rot[0]) < 0.001f &&
            MathF.Abs(cam.Rot[1]) < 0.001f &&
            MathF.Abs(cam.Rot[2]) < 0.001f;

        return isZeroPos && isZeroRot;
    }

    /// <summary>
    /// Computes the camera's forward look vector and up vector. Uses <see cref="RoomCameraData.Target"/> when
    /// populated; otherwise applies the provisional Euler convention
    /// <c>M = Rz(r2) * Ry(-r0) * Rx(r1)</c> with local forward <c>(0, 0, -1)</c> and up <c>(0, 1, 0)</c>.
    /// </summary>
    public static bool ComputeCameraForward(
        RoomCameraData cam,
        out Vector3 forward,
        out Vector3 up,
        out bool isExplicitTarget)
    {
        ArgumentNullException.ThrowIfNull(cam);

        if (cam.Target is { Length: >= 3 } && cam.Pos is { Length: >= 3 })
        {
            var diff = new Vector3(
                cam.Target[0] - cam.Pos[0],
                cam.Target[1] - cam.Pos[1],
                cam.Target[2] - cam.Pos[2]);
            if (diff.LengthSquared() > 1e-6f)
            {
                forward = Vector3.Normalize(diff);
                up = Vector3.UnitY;
                isExplicitTarget = true;
                return true;
            }
        }

        if (cam.Rot is not { Length: >= 3 } ||
            !float.IsFinite(cam.Rot[0]) ||
            !float.IsFinite(cam.Rot[1]) ||
            !float.IsFinite(cam.Rot[2]))
        {
            forward = Vector3.Zero;
            up = Vector3.UnitY;
            isExplicitTarget = false;
            return false;
        }

        var r0 = cam.Rot[0];
        var r1 = cam.Rot[1];
        var r2 = cam.Rot[2];
        var (c0, s0) = (MathF.Cos(r0), MathF.Sin(r0));
        var (c1, s1) = (MathF.Cos(r1), MathF.Sin(r1));
        var (c2, s2) = (MathF.Cos(r2), MathF.Sin(r2));

        // M = Rz(r2) * Ry(-r0) * Rx(r1); fwd = M * (0, 0, -1), up = M * (0, 1, 0)
        var rawForward = new Vector3(
            c2 * c1 * s0 - s2 * s1,
            s2 * c1 * s0 + c2 * s1,
            -c1 * c0);
        var rawUp = new Vector3(
            -c2 * s1 * s0 - s2 * c1,
            -s2 * s1 * s0 + c2 * c1,
            s1 * c0);

        if (rawForward.LengthSquared() < 1e-8f)
        {
            forward = Vector3.Zero;
            up = Vector3.UnitY;
            isExplicitTarget = false;
            return false;
        }

        forward = Vector3.Normalize(rawForward);
        up = rawUp.LengthSquared() > 1e-8f ? Vector3.Normalize(rawUp) : Vector3.UnitY;
        isExplicitTarget = false;
        return true;
    }

    /// <summary>
    /// Projects a camera's look direction onto a top-down target point <c>(tx, tz)</c> for SVG sightline rendering.
    /// </summary>
    public static bool TryComputeCameraTargetXZ(
        RoomCameraData cam,
        float referenceFloorY,
        float maxRayLength,
        out float tx,
        out float tz,
        out bool isExplicitTarget)
    {
        ArgumentNullException.ThrowIfNull(cam);

        if (cam.Target is { Length: >= 3 })
        {
            tx = cam.Target[0];
            tz = cam.Target[2];
            isExplicitTarget = true;
            return true;
        }

        if (cam.Pos is not { Length: >= 3 } ||
            !ComputeCameraForward(cam, out var forward, out _, out _))
        {
            tx = 0f;
            tz = 0f;
            isExplicitTarget = false;
            return false;
        }

        if (forward.Y < -0.05f && cam.Pos[1] > referenceFloorY)
        {
            var t = Math.Clamp((referenceFloorY - cam.Pos[1]) / forward.Y, 35f, maxRayLength);
            tx = cam.Pos[0] + forward.X * t;
            tz = cam.Pos[2] + forward.Z * t;
            isExplicitTarget = false;
            return true;
        }

        var horizLen = MathF.Sqrt(forward.X * forward.X + forward.Z * forward.Z);
        if (horizLen >= 1e-3f)
        {
            var len = MathF.Min(140f, maxRayLength * 0.45f);
            tx = cam.Pos[0] + (forward.X / horizLen) * len;
            tz = cam.Pos[2] + (forward.Z / horizLen) * len;
            isExplicitTarget = false;
            return true;
        }

        tx = 0f;
        tz = 0f;
        isExplicitTarget = false;
        return false;
    }

    /// <summary>
    /// Adds a room's <c>mTrans</c> stage offset to a room-local coordinate.
    /// </summary>
    public static float[] AddTranslation(float[] localPos, float[]? translation)
    {
        ArgumentNullException.ThrowIfNull(localPos);
        if (localPos.Length < 3)
            throw new ArgumentException("Position must have at least 3 elements.", nameof(localPos));

        var tx = translation is { Length: >= 1 } ? translation[0] : 0f;
        var ty = translation is { Length: >= 2 } ? translation[1] : 0f;
        var tz = translation is { Length: >= 3 } ? translation[2] : 0f;

        return
        [
            CleanZero(localPos[0] + tx),
            CleanZero(localPos[1] + ty),
            CleanZero(localPos[2] + tz),
        ];
    }

    private static float NormalizeDisplayDegrees(float degrees)
    {
        var rounded = MathF.Round(degrees, 1, MidpointRounding.AwayFromZero);
        return CleanZero(rounded);
    }

    private static float CleanZero(float value) => value == 0f ? 0f : value;
}
