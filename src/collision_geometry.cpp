#include "uam/detail/collision_geometry.h"
#include "uam/detail/offsets.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace uam::collision {
namespace {
struct Cursor {
    Bytes b;
    ModelReadStatus &status;
    std::size_t at{};
    Bytes Take(std::size_t count) {
        if (!status)
            return {};
        if (at > b.size() || count > b.size() - at) {
            status.Fail("Collision data bounds");
            at = b.size();
            return {};
        }
        const auto result = b.subspan(at, count);
        at += count;
        return result;
    }
    template <class T> T Get() {
        T value{};
        const auto bytes = Take(sizeof(value));
        if (status)
            std::memcpy(&value, bytes.data(), sizeof(value));
        return value;
    }
};
template <class T> T At(Bytes bytes, ModelReadStatus &status, std::size_t offset = 0) {
    Cursor r{bytes, status, offset};
    return r.Get<T>();
}
bool Finite(Point p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
bool Validate(const Geometry &geometry, ModelReadStatus &status) {
    if (!status)
        return false;
    if (geometry.vertices.size() > 4000000 || geometry.indices.size() > 24000000 ||
        geometry.indices.size() % 3)
        return status.Fail("Collision geometry count");
    for (const auto v : geometry.vertices)
        if (!Finite(v))
            return status.Fail("Nonfinite collision vertex");
    for (const auto index : geometry.indices)
        if (index >= geometry.vertices.size())
            return status.Fail("Collision index range");
    return true;
}
Cursor Native(const GamePackage &package, std::size_t index, ModelReadStatus &status) {
    const auto data = package.ExportData(index, status);
    std::size_t used{};
    package.Properties(data, status, &used);
    Cursor r{data, status, used};
    const auto guid = r.Get<std::uint32_t>();
    if (guid > 1)
        status.Fail("Cooked object GUID");
    if (guid)
        r.Take(16);
    return r;
}
bool Append(Geometry &to, const Geometry &from, ModelReadStatus &status,
            const Matrix &matrix = {}) {
    if (!status)
        return false;
    if (to.vertices.size() > 4000000 || to.indices.size() > 24000000 ||
        from.vertices.size() > 4000000 - to.vertices.size() ||
        from.indices.size() > 24000000 - to.indices.size())
        return status.Fail("Collision resource budget");
    const auto base = static_cast<std::uint32_t>(to.vertices.size());
    for (const auto v : from.vertices)
        to.vertices.push_back(TransformPoint(matrix, v));
    for (const auto index : from.indices)
        to.indices.push_back(base + index);
    return true;
}
void PrepareSharedStorage(Geometry &geometry) {
    if (geometry.vertices.empty())
        return;

    std::vector<Point> vertices;
    vertices.reserve(geometry.vertices.size() + 1);
    vertices.assign(geometry.vertices.begin(), geometry.vertices.end());
    vertices.emplace_back();
    vertices.pop_back();
    geometry.vertices.swap(vertices);
    geometry.indices.shrink_to_fit();
}
Geometry Triangle(Bytes data, std::size_t at, ModelReadStatus &status) {
    Cursor r{data, status, at + 8};
    const auto version = r.Get<std::uint32_t>();
    const auto layout = offsets::PhysXTriangleLayoutFor(version);
    if (!status || !layout) {
        status.Fail("Unsupported PhysX triangle format");
        return {};
    }
    const auto midphase = layout->midphaseId ? r.Get<std::uint32_t>() : 0U,
               flags = r.Get<std::uint32_t>();
    if (!status)
        return {};
    if (midphase > 1 || (flags & ~63U) || ((flags & 12U) == 12U)) {
        status.Fail("Unsupported PhysX triangle format");
        return {};
    }
    if (layout->edgeThreshold)
        r.Take(4);
    const auto nv = r.Get<std::uint32_t>(), nt = r.Get<std::uint32_t>();
    if (!status)
        return {};
    if (nv < 3 || nv > 4000000 || nt > 8000000) {
        status.Fail("PhysX triangle count");
        return {};
    }
    const auto vertices = r.Take(std::size_t(nv) * 12);
    const auto stride = flags & 4 ? 1U : flags & 8 ? 2U : 4U;
    const auto indices = r.Take(std::size_t(nt) * 3 * stride);
    if (!status)
        return {};
    Geometry result;
    result.vertices.resize(nv);
    std::memcpy(result.vertices.data(), vertices.data(), vertices.size());
    result.indices.reserve(std::size_t(nt) * 3);
    Cursor indexReader{indices, status};
    for (std::size_t i = 0; i < std::size_t(nt) * 3; ++i)
        result.indices.push_back(stride == 1   ? indexReader.Get<std::uint8_t>()
                                 : stride == 2 ? indexReader.Get<std::uint16_t>()
                                               : indexReader.Get<std::uint32_t>());
    if (flags & 1)
        r.Take(std::size_t(nt) * 2);
    if (flags & 2) {
        const auto maximum = r.Get<std::uint32_t>();
        r.Take(std::size_t(nt) * (maximum <= 255 ? 1 : maximum <= 65535 ? 2 : 4));
    }
    if (flags & 16)
        r.Take(std::size_t(nt) * 12);
    const auto tree = r.Get<std::uint32_t>();
    if (tree != (midphase ? 0x20345642U : 0x45525452U)) {
        status.Fail("PhysX triangle tree boundary");
        return {};
    }
    if (!Validate(result, status))
        return {};
    return result;
}
Geometry Convex(Bytes data, std::size_t at, ModelReadStatus &status) {
    Cursor r{data, status, at + 8};
    if (!offsets::SupportsPhysXConvexVersion(r.Get<std::uint32_t>())) {
        status.Fail("Unsupported PhysX convex version");
        return {};
    }
    r.Take(4);
    const auto header = [&](const char *magic) {
        const auto h = r.Take(12);
        if (!status)
            return std::uint32_t{};
        if (std::memcmp(h.data(), magic, 8)) {
            status.Fail("Unsupported convex hull header");
            return std::uint32_t{};
        }
        return At<std::uint32_t>(h, status, 8);
    };
    auto layout = offsets::PhysXConvexHullLayoutFor(header("ICE\1CLHL"));
    if (layout && layout->nestedHeader)
        layout = offsets::PhysXConvexHullLayoutFor(header("ICE\1CVHL"));
    if (!status || !layout) {
        status.Fail("Unsupported convex hull header");
        return {};
    }
    const auto nv = r.Get<std::uint32_t>(), edges = r.Get<std::uint32_t>(),
               np = r.Get<std::uint32_t>(), ni = r.Get<std::uint32_t>();
    if (!status)
        return {};
    if (nv < 4 || nv > 255 || np > 255 || ni > 65535 || (edges & 0x7fff) > 4096) {
        status.Fail("Convex hull count");
        return {};
    }
    const auto vertices = r.Take(nv * 12);
    if (layout->normalFlag)
        r.Take(2);
    const auto polygons = r.Take(np * 20), indices = r.Take(ni);
    if (!status)
        return {};
    Geometry result;
    result.vertices.resize(nv);
    std::memcpy(result.vertices.data(), vertices.data(), vertices.size());
    for (unsigned p = 0; p < np; ++p) {
        const auto start = At<std::uint16_t>(polygons, status, p * 20 + 16);
        const auto count = polygons[p * 20 + 18];
        if (count < 3 || start > ni || count > ni - start) {
            status.Fail("Convex polygon bounds");
            return {};
        }
        for (unsigned i = 1; i + 1 < count; ++i)
            result.indices.insert(result.indices.end(),
                                  {indices[start], indices[start + i], indices[start + i + 1]});
    }
    if (!Validate(result, status))
        return {};
    return result;
}
Point Vector(const std::vector<Property> &properties, const char *name, ModelReadStatus &status,
             Point fallback = {}) {
    const auto *value = FindProperty(properties, name);
    if (!value)
        return fallback;
    if (value->value.size() != 12) {
        status.Fail("Collision vector size");
        return {};
    }
    return At<Point>(value->value, status);
}
float Scalar(const std::vector<Property> &properties, const char *name, ModelReadStatus &status,
             float fallback = 0) {
    const auto *value = FindProperty(properties, name);
    return value ? At<float>(value->value, status) : fallback;
}
Geometry RoundedPrimitive(float radius, float length, ModelReadStatus &status) {
    if (!status)
        return {};
    if (!std::isfinite(radius) || !std::isfinite(length) || radius < 0 || length < 0) {
        status.Fail("Invalid rounded collision dimensions");
        return {};
    }
    Geometry g;
    if (radius == 0)
        return g;
    constexpr double pi = 3.14159265358979323846;
    const auto step =
        std::max(2 * std::acos(std::clamp(1 - .25 / double(radius), -1., 1.)), 2 * pi / 256);
    const unsigned slices =
        std::clamp((static_cast<unsigned>(std::ceil(2 * pi / step)) + 3) / 4 * 4, 16U, 256U);
    const unsigned capSteps = slices / 4;
    const float half = length * .5f;
    g.vertices.push_back({0, 0, -half - radius});
    const auto ring = [&](double angle, float center) {
        const float r = radius * std::cos(angle), z = center + radius * std::sin(angle);
        const auto start = static_cast<std::uint32_t>(g.vertices.size());
        for (unsigned i = 0; i < slices; ++i) {
            const auto a = 2 * pi * i / slices;
            g.vertices.push_back({float(r * std::cos(a)), float(r * std::sin(a)), z});
        }
        if (start == 1)
            for (unsigned i = 0; i < slices; ++i)
                g.indices.insert(g.indices.end(), {0, start + (i + 1) % slices, start + i});
        else
            for (unsigned i = 0; i < slices; ++i) {
                const auto next = (i + 1) % slices, previous = start - slices;
                g.indices.insert(g.indices.end(), {previous + i, previous + next, start + i,
                                                   previous + next, start + next, start + i});
            }
    };
    for (unsigned i = 1; i <= capSteps; ++i)
        ring(-pi / 2 + pi / 2 * i / capSteps, -half);
    if (length > 0)
        ring(0, half);
    for (unsigned i = 1; i < capSteps; ++i)
        ring(pi / 2 * i / capSteps, half);
    const auto top = static_cast<std::uint32_t>(g.vertices.size()), last = top - slices;
    g.vertices.push_back({0, 0, half + radius});
    for (unsigned i = 0; i < slices; ++i)
        g.indices.insert(g.indices.end(), {last + i, last + (i + 1) % slices, top});
    if (!Validate(g, status))
        return {};
    return g;
}
}
Point TransformPoint(const Matrix &t, Point p) {
    const auto &m = t.values;
    return {m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3],
            m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
            m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]};
}
Matrix Multiply(const Matrix &a, const Matrix &b) {
    Matrix out;
    for (unsigned r = 0; r < 3; ++r) {
        for (unsigned c = 0; c < 3; ++c) {
            out.values[r * 4 + c] = 0;
            for (unsigned k = 0; k < 3; ++k)
                out.values[r * 4 + c] += a.values[r * 4 + k] * b.values[k * 4 + c];
        }
        out.values[r * 4 + 3] = a.values[r * 4 + 3];
        for (unsigned k = 0; k < 3; ++k)
            out.values[r * 4 + 3] += a.values[r * 4 + k] * b.values[k * 4 + 3];
    }
    return out;
}
namespace {
bool TryQuaternionTransform(std::array<float, 4> q, Point t, Point s, Matrix &output) noexcept {
    float n = 0;
    for (const auto v : q)
        n += v * v;
    if (!std::isfinite(n) || std::abs(n - 1) > 0.02f || !Finite(t) || !Finite(s))
        return false;
    for (auto &v : q)
        v /= std::sqrt(n);
    const auto [x, y, z, w] = q;
    Matrix m;
    m.values = {(1 - 2 * y * y - 2 * z * z) * s.x, (2 * x * y - 2 * z * w) * s.y,
                (2 * x * z + 2 * y * w) * s.z,     t.x,
                (2 * x * y + 2 * z * w) * s.x,     (1 - 2 * x * x - 2 * z * z) * s.y,
                (2 * y * z - 2 * x * w) * s.z,     t.y,
                (2 * x * z - 2 * y * w) * s.x,     (2 * y * z + 2 * x * w) * s.y,
                (1 - 2 * x * x - 2 * y * y) * s.z, t.z};
    for (const auto value : m.values)
        if (!std::isfinite(value))
            return false;
    output = m;
    return true;
}
}

Matrix Transform(Point t, Point r, Point s, ModelReadStatus &status) {
    if (!status)
        return {};
    constexpr double k = 3.14159265358979323846 / 360.;
    const auto sp = std::sin(r.x * k), cp = std::cos(r.x * k), sy = std::sin(r.y * k),
               cy = std::cos(r.y * k), sr = std::sin(r.z * k), cr = std::cos(r.z * k);
    Matrix result;
    if (!TryQuaternionTransform(
            {float(cr * sp * sy - sr * cp * cy), float(-cr * sp * cy - sr * cp * sy),
             float(cr * cp * sy - sr * sp * cy), float(cr * cp * cy + sr * sp * sy)},
            t, s, result))
        status.Fail("Invalid scene transform");
    return result;
}
Geometry DecodeBodyCollision(const GamePackage &p, std::size_t index, ModelReadStatus &status) {
    if (!status)
        return {};
    if (index >= p.Exports().size() ||
        p.ObjectName(p.Exports()[index].type, status) != "BodySetup") {
        status.Fail("Expected collision BodySetup");
        return {};
    }
    auto r = Native(p, index, status);
    r.Take(16);
    const auto cooked = r.Get<std::uint32_t>();
    if (cooked > 1) {
        status.Fail("BodySetup cooked flag");
        return {};
    }
    if (!status)
        return {};
    Geometry triangles, convex;
    if (cooked) {
        const auto present = r.Get<std::uint32_t>();
        if (present > 1) {
            status.Fail("BodySetup data flag");
            return {};
        }
        const auto formats = r.Get<std::uint32_t>();
        if (formats > 8) {
            status.Fail("Collision format count");
            return {};
        }
        for (unsigned f = 0; f < formats && status; ++f) {
            const auto format = p.Name(r.Take(8), status);
            const auto flags = r.Get<std::uint32_t>(), count = r.Get<std::uint32_t>(),
                       size = r.Get<std::uint32_t>();
            r.Take(8);

            constexpr std::uint32_t singleUse = 1U << 3, inlinePayload = 1U << 6;
            if ((flags & ~singleUse) != inlinePayload) {
                status.Fail("Unsupported collision bulk layout");
                return {};
            }
            if (size != count || size > 32 * 1024 * 1024) {
                status.Fail("Invalid collision bulk size");
                return {};
            }
            const auto bytes = r.Take(size);
            if (!status)
                return {};
            if (format != "PhysXGeneric")
                continue;
            if (bytes.size() < 13 || bytes[0] != 1) {
                status.Fail("PhysX collision endian");
                return {};
            }
            const auto convexCount = At<std::uint32_t>(bytes, status, 1),
                       mirrorCount = At<std::uint32_t>(bytes, status, 5),
                       triCount = At<std::uint32_t>(bytes, status, 9);
            unsigned nc = 0, nt = 0;
            for (std::size_t at = 13; at + 16 <= bytes.size() && status; ++at)
                if (!std::memcmp(bytes.data() + at, "NXS\1", 4)) {
                    if (!std::memcmp(bytes.data() + at + 4, "MESH", 4)) {
                        const auto mesh = Triangle(bytes, at, status);
                        Append(triangles, mesh, status);
                        ++nt;
                    } else if (!std::memcmp(bytes.data() + at + 4, "CVXM", 4)) {
                        const auto mesh = Convex(bytes, at, status);
                        if (nc < convexCount)
                            Append(convex, mesh, status);
                        ++nc;
                    }
                }
            if (!status)
                return {};
            if (nt != triCount || std::uint64_t(nc) != std::uint64_t(convexCount) + mirrorCount) {
                status.Fail("Incomplete cooked collision records");
                return {};
            }
        }
    }
    if (!status)
        return {};
    if (!triangles.indices.empty()) {
        PrepareSharedStorage(triangles);
        return triangles;
    }
    const auto properties = p.Properties(p.ExportData(index, status), status);
    const auto *agg = FindProperty(properties, "AggGeom");
    if (agg)
        for (const auto &array : p.Properties(agg->value, status)) {
            if (!status)
                return {};
            if (array.type != "ArrayProperty" || array.name == "ConvexElems")
                continue;
            if (array.name == "SphereElems" || array.name == "SphylElems") {
                for (const auto &shape : p.StructArray(array, status)) {
                    const auto geometry = RoundedPrimitive(
                        Scalar(shape, "Radius", status),
                        array.name == "SphylElems" ? Scalar(shape, "Length", status) : 0.f, status);
                    const auto transform =
                        Transform(Vector(shape, "Center", status),
                                  Vector(shape, "Rotation", status), {1, 1, 1}, status);
                    if (!Append(convex, geometry, status, transform))
                        return {};
                }
                continue;
            }
            if (array.name != "BoxElems") {
                if (At<std::uint32_t>(array.value, status)) {
                    status.Fail("Unsupported simple collision shape: ");
                    return {};
                }
                continue;
            }
            for (const auto &box : p.StructArray(array, status)) {
                const auto x = Scalar(box, "X", status) / 2, y = Scalar(box, "Y", status) / 2,
                           z = Scalar(box, "Z", status) / 2;
                if (!status)
                    return {};
                if (!(x >= 0 && y >= 0 && z >= 0)) {
                    status.Fail("Invalid collision box dimensions");
                    return {};
                }
                if (unsigned(x > 0) + unsigned(y > 0) + unsigned(z > 0) < 2)
                    continue;
                Geometry g;
                g.vertices = {{-x, -y, -z}, {x, -y, -z}, {x, y, -z}, {-x, y, -z},
                              {-x, -y, z},  {x, -y, z},  {x, y, z},  {-x, y, z}};
                g.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                             1, 2, 6, 1, 6, 5, 2, 3, 7, 2, 7, 6, 3, 0, 4, 3, 4, 7};
                const auto transform =
                    Transform(Vector(box, "Center", status), Vector(box, "Rotation", status),
                              {1, 1, 1}, status);
                if (!Append(convex, g, status, transform))
                    return {};
            }
        }
    if (!Validate(convex, status))
        return {};
    PrepareSharedStorage(convex);
    return convex;
}
std::int32_t StaticMeshBodyReference(const GamePackage &p, std::size_t index,
                                     ModelReadStatus &status) {
    if (!status)
        return 0;
    if (index >= p.Exports().size() ||
        p.ObjectName(p.Exports()[index].type, status) != "StaticMesh") {
        status.Fail("Expected StaticMesh export");
        return 0;
    }
    auto r = Native(p, index, status);
    r.Take(2);
    if (r.Get<std::uint32_t>() != 1) {
        status.Fail("StaticMesh is not cooked");
        return 0;
    }
    const auto body = r.Get<std::int32_t>();
    if (!status)
        return 0;
    if (body > 0 &&
        (std::size_t(body) > p.Exports().size() ||
         p.ObjectName(p.Exports()[std::size_t(body) - 1].type, status) != "BodySetup")) {
        status.Fail("StaticMesh BodySetup reference type");
        return 0;
    }
    return body;
}
Geometry DecodeLandscapeCollision(const GamePackage &p, std::size_t index, float scale,
                                  ModelReadStatus &status, bool mirrored) {
    if (!status)
        return {};
    if (!std::isfinite(scale) || scale <= 0) {
        status.Fail("Landscape collision scale");
        return {};
    }
    auto r = Native(p, index, status);
    if (r.Get<std::uint32_t>() != 1 || r.Get<std::uint32_t>() != 1) {
        status.Fail("Landscape cooked bulk layout");
        return {};
    }
    const auto bytes = r.Take(r.Get<std::uint32_t>());
    Cursor h{bytes, status};
    const auto magic = h.Take(12);
    if (!status)
        return {};
    if (std::memcmp(magic.data(), "NXS\1HFHF", 8) || At<std::uint32_t>(magic, status, 8) != 1) {
        status.Fail("PhysX heightfield header");
        return {};
    }
    const auto rows = h.Get<std::uint32_t>(), cols = h.Get<std::uint32_t>();
    if (rows < 2 || cols < 2 || rows > 4096 || cols > 4096 ||
        std::uint64_t(rows) * cols > 4000000) {
        status.Fail("Heightfield dimensions");
        return {};
    }
    h.Take(20);
    h.Take(2);
    if (h.Get<std::uint32_t>() != 1) {
        status.Fail("Heightfield sample format");
        return {};
    }
    h.Take(24);
    if (h.Get<std::uint32_t>() != 4 || h.Get<std::uint32_t>() != rows * cols) {
        status.Fail("Heightfield sample count");
        return {};
    }
    h.Take(8);
    const auto samples = h.Take(std::size_t(rows) * cols * 4);
    if (!status)
        return {};
    if (h.at != bytes.size()) {
        status.Fail("Heightfield payload boundary");
        return {};
    }
    Geometry g;
    g.heightfield = true;
    g.vertices.reserve(std::size_t(rows) * cols);

    for (unsigned row = 0; row < rows; ++row)
        for (unsigned col = 0; col < cols; ++col) {
            const auto x = mirrored ? row : rows - 1 - row;
            g.vertices.push_back(
                {float(x) * scale, float(col) * scale,
                 float(At<std::int16_t>(samples, status, (std::size_t(row) * cols + col) * 4)) /
                     128.f});
        }
    for (unsigned row = 0; row + 1 < rows; ++row)
        for (unsigned col = 0; col + 1 < cols; ++col) {
            const auto a = row * cols + col, b = a + 1, c = a + cols, d = c + 1;
            const auto m0 = samples[a * 4 + 2], m1 = samples[a * 4 + 3];
            if (m0 & 128) {
                if ((m0 & 127) != 127)
                    g.indices.insert(g.indices.end(), {c, a, d});
                if ((m1 & 127) != 127)
                    g.indices.insert(g.indices.end(), {b, d, a});
            } else {
                if ((m0 & 127) != 127)
                    g.indices.insert(g.indices.end(), {a, b, c});
                if ((m1 & 127) != 127)
                    g.indices.insert(g.indices.end(), {d, c, b});
            }
        }
    if (!Validate(g, status))
        return {};
    PrepareSharedStorage(g);
    return g;
}
std::vector<Matrix> DecodeInstanceTransforms(const GamePackage &p, std::size_t index,
                                             ModelReadStatus &status) {
    if (!status)
        return {};
    auto r = Native(p, index, status);
    const auto lods = r.Get<std::uint32_t>();
    if (lods > 16) {
        status.Fail("Instance LOD count");
        return {};
    }
    for (unsigned i = 0; i < lods && status; ++i) {
        const auto global = r.Get<std::uint8_t>(), local = r.Get<std::uint8_t>();
        if (!(global & 2))
            r.Take(16);
        if (!(local & 1)) {
            const auto colors = r.Get<std::uint8_t>();
            if (colors) {
                status.Fail("Unsupported instance vertex colors");
                return {};
            }
        }
    }
    if (r.Get<std::uint32_t>() != 1 || r.Get<std::uint32_t>() != 64) {
        status.Fail("Unsupported per-instance matrix layout");
        return {};
    }
    const auto count = r.Get<std::uint32_t>();
    if (count > 1000000) {
        status.Fail("Instance count limit");
        return {};
    }
    const auto bytes = r.Take(std::size_t(count) * 64);
    if (!status)
        return {};
    Cursor instances{bytes, status};
    std::vector<Matrix> result;
    result.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
        const auto block = instances.Take(64);
        std::array<float, 16> values{};
        std::memcpy(values.data(), block.data(), 64);
        for (const auto value : values)
            if (!std::isfinite(value)) {
                status.Fail("Nonfinite instance matrix");
                return {};
            }
        if (std::abs(values[3]) > 1e-5f || std::abs(values[7]) > 1e-5f ||
            std::abs(values[11]) > 1e-5f || std::abs(values[15] - 1) > 1e-5f) {
            status.Fail("Nonaffine instance matrix");
            return {};
        }
        Matrix matrix;
        for (unsigned row = 0; row < 3; ++row)
            for (unsigned col = 0; col < 4; ++col)
                matrix.values[row * 4 + col] = values[col * 4 + row];
        result.push_back(matrix);
    }
    return result;
}
CollisionResponse ReadWeaponResponse(const GamePackage &p, const std::vector<Property> &props,
                                     const char *field, ModelReadStatus &status, Region region,
                                     CollisionResponse fallback) {
    if (!status)
        return CollisionResponse::Unknown;
    const auto *body = FindProperty(props, field);
    if (!body)
        return fallback;
    const auto values = p.Properties(body->value, status);
    auto result = fallback;
    if (const auto *enabled = FindProperty(values, "CollisionEnabled")) {
        const auto value = p.Name(enabled->value, status);
        if (!status)
            return CollisionResponse::Unknown;
        if (value.ends_with("NoCollision") || value.ends_with("PhysicsOnly"))
            return CollisionResponse::Ignore;
    }
    if (const auto *profile = FindProperty(values, "CollisionProfileName")) {
        const auto name = p.Name(profile->value, status);
        if (!status)
            return CollisionResponse::Unknown;
        if (const auto preset = offsets::ResolveCollisionPreset(region, name)) {
            if (!preset->queryEnabled)
                return CollisionResponse::Ignore;
            result =
                preset->weaponResponse == 2 ? CollisionResponse::Block : CollisionResponse::Ignore;
        } else if (name != "None" && name != "Custom")
            result = CollisionResponse::Unknown;
    }
    std::optional<CollisionResponse> weaponResponse, legacyResponse;
    if (const auto *responses = FindProperty(values, "CollisionResponses"))
        for (const auto &list : p.Properties(responses->value, status))
            if (list.name == "ResponseArray")
                for (const auto &item : p.StructArray(list, status)) {
                    const auto *channel = FindProperty(item, "Channel");
                    if (!channel)
                        channel = FindProperty(item, "Name");
                    const auto *response = FindProperty(item, "Response");
                    if (channel && response) {
                        const auto channelName = p.Name(channel->value, status);
                        if (channelName != offsets::WeaponTraceChannel() &&
                            channelName != offsets::LegacyWeaponTraceChannel())
                            continue;
                        const auto name = p.Name(response->value, status);
                        const auto value =
                            name.ends_with("ECR_Block")
                                ? CollisionResponse::Block
                                : (name.ends_with("ECR_Ignore") || name.ends_with("ECR_Overlap")
                                       ? CollisionResponse::Ignore
                                       : CollisionResponse::Unknown);
                        if (channelName == offsets::WeaponTraceChannel())
                            weaponResponse = value;
                        else
                            legacyResponse = value;
                    }
                }
    return status ? weaponResponse.value_or(legacyResponse.value_or(result))
                  : CollisionResponse::Unknown;
}
}
