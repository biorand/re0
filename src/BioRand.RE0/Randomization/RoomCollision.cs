using System.Buffers.Binary;
using System.Numerics;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Parses a room's actor movement collision mesh (<c>&lt;room&gt;a.sbc</c>) and measures horizontal
/// clearance around enemy spawn points.
/// </summary>
public sealed class RoomCollision
{
    public const uint PrimaryWallMask = 0x1;
    public const uint EnemyWallMask = 0x4;
    public const uint DefaultWallMask = PrimaryWallMask | EnemyWallMask;
    public const float MaxClearance = 150f;

    private const int HeaderSize = 0xA4;
    private const int BvhHeaderSize = 0x80;
    private const int FaceStride = 32;
    private const int VertexStride = 16;
    private const int LayerStride = 32;
    private const int PairStride = 10;

    private readonly Vector3[] _vertices;
    private readonly Face[] _faces;
    private readonly uint[] _layerMasks;

    private RoomCollision(Vector3[] vertices, Face[] faces, uint[] layerMasks)
    {
        _vertices = vertices;
        _faces = faces;
        _layerMasks = layerMasks;
    }

    public static string GetSceneArcRelativePath(string room) => Path.Combine("arc", "scene", $"{room}.arc");

    public static string GetCollisionEntryPath(string room) => $"scene\\scr\\{room}a.sbc";

    public static RoomCollision FromSceneArc(ArcFile sceneArc, string room) =>
        FromSbc(sceneArc.GetFileData(GetCollisionEntryPath(room)).Span);

    /// <summary>
    /// Parses a binary <c>SBC\xff</c> collision resource.
    /// </summary>
    public static RoomCollision FromSbc(ReadOnlySpan<byte> data)
    {
        if (data.Length < HeaderSize ||
            data[0] != (byte)'S' ||
            data[1] != (byte)'B' ||
            data[2] != (byte)'C' ||
            data[3] != 0xFF)
        {
            throw new InvalidDataException("Invalid SBC collision header.");
        }

        var objectCount = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(0x10, 2));
        var stageCount = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(0x12, 2));
        var pairCount = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(0x14, 4));
        var faceCount = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(0x18, 4));
        var vertexCount = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(0x1C, 4));
        var bvhSize = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(0x50, 4));

        if (objectCount != 1)
            throw new InvalidDataException($"Unsupported SBC object count {objectCount}.");

        var facesOffset = (long)HeaderSize + bvhSize + BvhHeaderSize;
        var verticesOffset = facesOffset + (long)faceCount * FaceStride;
        var typesOffset = verticesOffset + (long)vertexCount * VertexStride;
        var pairsOffset = typesOffset + (long)stageCount * LayerStride;
        var totalSize = pairsOffset + (long)pairCount * PairStride;
        if (totalSize != data.Length)
            throw new InvalidDataException($"SBC length mismatch: expected {totalSize} bytes, got {data.Length}.");

        var vertices = new Vector3[vertexCount];
        for (var i = 0; i < vertices.Length; i++)
        {
            var offset = (int)verticesOffset + i * VertexStride;
            vertices[i] = new Vector3(
                BinaryPrimitives.ReadSingleLittleEndian(data.Slice(offset, 4)),
                BinaryPrimitives.ReadSingleLittleEndian(data.Slice(offset + 4, 4)),
                BinaryPrimitives.ReadSingleLittleEndian(data.Slice(offset + 8, 4)));
        }

        var layerMasks = new uint[stageCount];
        for (var i = 0; i < layerMasks.Length; i++)
        {
            var offset = (int)typesOffset + i * LayerStride;
            layerMasks[i] = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(offset, 4));
        }

        var faces = new Face[faceCount];
        for (var i = 0; i < faces.Length; i++)
        {
            var offset = (int)facesOffset + i * FaceStride;
            var normal = new Vector3(
                BinaryPrimitives.ReadSingleLittleEndian(data.Slice(offset, 4)),
                BinaryPrimitives.ReadSingleLittleEndian(data.Slice(offset + 4, 4)),
                BinaryPrimitives.ReadSingleLittleEndian(data.Slice(offset + 8, 4)));
            var v0 = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset + 0x0C, 2));
            var v1 = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset + 0x0E, 2));
            var v2 = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset + 0x10, 2));
            var typeIndex = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(offset + 0x12, 2));
            if (v0 >= vertexCount || v1 >= vertexCount || v2 >= vertexCount)
                throw new InvalidDataException($"SBC face {i} references out-of-range vertex index.");
            if (typeIndex >= stageCount)
                throw new InvalidDataException($"SBC face {i} references out-of-range layer index {typeIndex}.");

            faces[i] = new Face(normal, v0, v1, v2, typeIndex);
        }

        return new RoomCollision(vertices, faces, layerMasks);
    }

    /// <summary>
    /// Returns the largest wall-free horizontal disk radius (cm, capped at <see cref="MaxClearance"/>)
    /// containing <paramref name="position"/>, or <c>0</c> if the point lies outside walkable space.
    /// </summary>
    public float MeasureClearance(Vector3 position, uint wallMask = DefaultWallMask)
    {
        var segments = ExtractWallSegments(position.Y, wallMask);
        if (segments.Count == 0)
            return MaxClearance;

        var px = position.X;
        var pz = position.Z;
        if (!IsInsideWalkable(px, pz, segments))
            return 0f;

        var bestR = MathF.Min(WallDistance(px, pz, segments), MaxClearance);
        var bestX = px;
        var bestZ = pz;

        const float CoarseStep = 5f;
        var steps = (int)(MaxClearance / CoarseStep);
        for (var ix = -steps; ix <= steps; ix++)
        {
            for (var iz = -steps; iz <= steps; iz++)
            {
                var dx = ix * CoarseStep;
                var dz = iz * CoarseStep;
                var distFromSpawn = Hypot(dx, dz);
                if (distFromSpawn > MaxClearance)
                    continue;

                var cx = px + dx;
                var cz = pz + dz;
                var wallDist = MathF.Min(WallDistance(cx, cz, segments), MaxClearance);
                if (wallDist > bestR && wallDist >= distFromSpawn && !CrossesWall(px, pz, cx, cz, segments))
                {
                    bestR = wallDist;
                    bestX = cx;
                    bestZ = cz;
                }
            }
        }

        RefineDisk(px, pz, 1f, 5, segments, ref bestR, ref bestX, ref bestZ);
        RefineDisk(px, pz, 0.5f, 2, segments, ref bestR, ref bestX, ref bestZ);
        return MathF.Round(bestR, 1);
    }

    private List<WallSegment> ExtractWallSegments(float y, uint wallMask)
    {
        var segments = new List<WallSegment>();
        var seen = new HashSet<(int, int, int, int, int, int)>();

        foreach (var face in _faces)
        {
            if ((_layerMasks[face.TypeIndex] & wallMask) == 0 || MathF.Abs(face.Normal.Y) > 0.7f)
                continue;

            var p0 = _vertices[face.V0];
            var p1 = _vertices[face.V1];
            var p2 = _vertices[face.V2];
            var yMin = MathF.Min(p0.Y, MathF.Min(p1.Y, p2.Y));
            var yMax = MathF.Max(p0.Y, MathF.Max(p1.Y, p2.Y));
            if (yMax < y + 10f || yMin > y + 55f)
                continue;

            if (!TryGetLongestXzEdge(p0, p1, p2, out var ax, out var az, out var bx, out var bz))
                continue;

            var normalLen = Hypot(face.Normal.X, face.Normal.Z);
            if (normalLen < 1e-4f)
                continue;

            var nx = face.Normal.X / normalLen;
            var nz = face.Normal.Z / normalLen;
            var key = (
                (int)MathF.Round(MathF.Min(ax, bx) * 10f),
                (int)MathF.Round(MathF.Min(az, bz) * 10f),
                (int)MathF.Round(MathF.Max(ax, bx) * 10f),
                (int)MathF.Round(MathF.Max(az, bz) * 10f),
                (int)MathF.Round(nx * 100f),
                (int)MathF.Round(nz * 100f));
            if (seen.Add(key))
                segments.Add(new WallSegment(ax, az, bx, bz, nx, nz));
        }

        return segments;
    }

    private static bool TryGetLongestXzEdge(
        Vector3 p0,
        Vector3 p1,
        Vector3 p2,
        out float ax,
        out float az,
        out float bx,
        out float bz)
    {
        var d01 = LengthSqXz(p0, p1);
        var d12 = LengthSqXz(p1, p2);
        var d20 = LengthSqXz(p2, p0);

        var maxLenSq = d01;
        var a = p0;
        var b = p1;
        if (d12 > maxLenSq)
        {
            maxLenSq = d12;
            a = p1;
            b = p2;
        }
        if (d20 > maxLenSq)
        {
            maxLenSq = d20;
            a = p2;
            b = p0;
        }

        ax = a.X;
        az = a.Z;
        bx = b.X;
        bz = b.Z;
        return maxLenSq >= 1f;
    }

    private static float LengthSqXz(Vector3 a, Vector3 b)
    {
        var dx = a.X - b.X;
        var dz = a.Z - b.Z;
        return dx * dx + dz * dz;
    }

    private static void RefineDisk(
        float px,
        float pz,
        float step,
        int span,
        List<WallSegment> segments,
        ref float bestR,
        ref float bestX,
        ref float bestZ)
    {
        var baseX = bestX;
        var baseZ = bestZ;
        for (var ix = -span; ix <= span; ix++)
        {
            for (var iz = -span; iz <= span; iz++)
            {
                var cx = baseX + ix * step;
                var cz = baseZ + iz * step;
                var distFromSpawn = Hypot(cx - px, cz - pz);
                if (distFromSpawn > MaxClearance)
                    continue;

                var wallDist = MathF.Min(WallDistance(cx, cz, segments), MaxClearance);
                if (wallDist > bestR && wallDist >= distFromSpawn && !CrossesWall(px, pz, cx, cz, segments))
                {
                    bestR = wallDist;
                    bestX = cx;
                    bestZ = cz;
                }
            }
        }
    }

    private static bool IsInsideWalkable(float px, float pz, List<WallSegment> segments)
    {
        var bestDist = float.MaxValue;
        var behindNearest = false;
        foreach (var seg in segments)
        {
            var (dist, t) = SegmentDistance(px, pz, seg);
            if (dist < bestDist)
            {
                bestDist = dist;
                var signedDist = (px - seg.Ax) * seg.Nx + (pz - seg.Az) * seg.Nz;
                behindNearest = t > 0.01f && t < 0.99f && signedDist < -1f;
            }
        }
        if (behindNearest)
            return false;

        var frontHits = 0;
        var backHits = 0;
        for (var i = 0; i < 24; i++)
        {
            var angle = i * (MathF.PI / 12f);
            var (dz, dx) = MathF.SinCos(angle);
            var bestT = float.MaxValue;
            var bestDot = 0f;
            foreach (var seg in segments)
            {
                if (TryRaySegmentHit(px, pz, dx, dz, seg, out var t) && t < bestT)
                {
                    bestT = t;
                    bestDot = dx * seg.Nx + dz * seg.Nz;
                }
            }

            if (bestT < float.MaxValue)
            {
                if (bestDot < -0.01f)
                    frontHits++;
                else if (bestDot > 0.01f)
                    backHits++;
            }
        }

        return frontHits > backHits;
    }

    private static float WallDistance(float px, float pz, List<WallSegment> segments)
    {
        var minDist = float.MaxValue;
        foreach (var seg in segments)
        {
            var (dist, _) = SegmentDistance(px, pz, seg);
            if (dist < minDist)
                minDist = dist;
        }
        return minDist;
    }

    private static bool CrossesWall(float x0, float z0, float x1, float z1, List<WallSegment> segments)
    {
        var dx = x1 - x0;
        var dz = z1 - z0;
        var len = Hypot(dx, dz);
        if (len < 1e-6f)
            return false;

        var ux = dx / len;
        var uz = dz / len;
        foreach (var seg in segments)
        {
            if (TryRaySegmentHit(x0, z0, ux, uz, seg, out var t) && t < len - 1e-3f)
                return true;
        }
        return false;
    }

    private static (float Distance, float T) SegmentDistance(float px, float pz, WallSegment seg)
    {
        var dx = seg.Bx - seg.Ax;
        var dz = seg.Bz - seg.Az;
        var lenSq = dx * dx + dz * dz;
        var t = Math.Clamp(((px - seg.Ax) * dx + (pz - seg.Az) * dz) / lenSq, 0f, 1f);
        var cx = seg.Ax + t * dx;
        var cz = seg.Az + t * dz;
        return (Hypot(px - cx, pz - cz), t);
    }

    private static float Hypot(float x, float y) => MathF.Sqrt(x * x + y * y);

    private static bool TryRaySegmentHit(
        float px,
        float pz,
        float dx,
        float dz,
        WallSegment seg,
        out float t)
    {
        var sx = seg.Bx - seg.Ax;
        var sz = seg.Bz - seg.Az;
        var denom = dx * sz - dz * sx;
        if (MathF.Abs(denom) < 1e-9f)
        {
            t = 0f;
            return false;
        }

        var qpx = seg.Ax - px;
        var qpz = seg.Az - pz;
        t = (qpx * sz - qpz * sx) / denom;
        var u = (qpx * dz - qpz * dx) / denom;
        return t > 1e-3f && u >= -1e-6f && u <= 1f + 1e-6f;
    }

    private readonly record struct Face(Vector3 Normal, ushort V0, ushort V1, ushort V2, ushort TypeIndex);

    private readonly record struct WallSegment(float Ax, float Az, float Bx, float Bz, float Nx, float Nz);
}
