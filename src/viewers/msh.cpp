#include "viewers/msh.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace dnt::viewers {
namespace {

// Bounds-checked little-endian reader over a byte span.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : data_(bytes) {}

    std::size_t pos() const noexcept { return pos_; }
    std::size_t remaining() const noexcept { return data_.size() - pos_; }
    bool ok() const noexcept { return ok_; }
    const std::string& problem() const noexcept { return problem_; }

    void fail(std::string msg) {
        if (ok_) {
            ok_ = false;
            problem_ = std::move(msg);
        }
    }

    bool need(std::uint64_t n) {
        if (!ok_) return false;
        if (n > remaining()) {
            fail("unexpected end of input at offset " + std::to_string(pos_));
            return false;
        }
        return true;
    }

    bool skip(std::uint64_t n) {
        if (!need(n)) return false;
        pos_ += static_cast<std::size_t>(n);
        return true;
    }

    std::uint8_t u8() {
        if (!need(1)) return 0;
        return data_[pos_++];
    }

    std::int16_t i16() {
        if (!need(2)) return 0;
        const std::uint16_t v = static_cast<std::uint16_t>(data_[pos_]) |
                                (static_cast<std::uint16_t>(data_[pos_ + 1]) << 8);
        pos_ += 2;
        return static_cast<std::int16_t>(v);
    }

    std::int32_t i32() {
        if (!need(4)) return 0;
        const std::uint32_t v = static_cast<std::uint32_t>(data_[pos_]) |
                                (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8) |
                                (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16) |
                                (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24);
        pos_ += 4;
        return static_cast<std::int32_t>(v);
    }

    float f32() {
        const std::int32_t bits = i32();
        float f = 0.0f;
        std::memcpy(&f, &bits, sizeof f);
        return f;
    }

    // DNStringUtils.readFixedLengthNTString: fixed `size` bytes, stop at first NUL.
    std::string fixed_nt(std::size_t size) {
        if (!need(size)) return {};
        const std::uint8_t* p = data_.data() + pos_;
        std::size_t len = 0;
        while (len < size && p[len] != 0) ++len;
        std::string s(reinterpret_cast<const char*>(p), len);
        pos_ += size;
        return s;
    }

    bool read_i16_array(std::size_t count, std::vector<std::int16_t>& out) {
        if (!need(static_cast<std::uint64_t>(count) * 2)) return false;
        out.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint16_t v = static_cast<std::uint16_t>(data_[pos_]) |
                                    (static_cast<std::uint16_t>(data_[pos_ + 1]) << 8);
            out[i] = static_cast<std::int16_t>(v);
            pos_ += 2;
        }
        return true;
    }

    bool read_i32_array(std::size_t count, std::vector<std::int32_t>& out) {
        if (!need(static_cast<std::uint64_t>(count) * 4)) return false;
        out.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint32_t v = static_cast<std::uint32_t>(data_[pos_]) |
                                    (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8) |
                                    (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16) |
                                    (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24);
            out[i] = static_cast<std::int32_t>(v);
            pos_ += 4;
        }
        return true;
    }

    bool read_f32_array(std::size_t count, std::vector<float>& out) {
        if (!need(static_cast<std::uint64_t>(count) * 4)) return false;
        out.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint32_t bits = static_cast<std::uint32_t>(data_[pos_]) |
                                       (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8) |
                                       (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16) |
                                       (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24);
            std::memcpy(&out[i], &bits, sizeof(float));
            pos_ += 4;
        }
        return true;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
    std::string problem_;
};

bool parse_mesh(Reader& r, bool msh_has_bones, Mesh& mesh) {
    const std::size_t start = r.pos();
    mesh = Mesh{};
    mesh.sceneName = r.fixed_nt(MSH_MESH_NAME_SIZE);
    mesh.meshName = r.fixed_nt(MSH_MESH_NAME_SIZE);
    mesh.numVertex = r.i32();
    mesh.numIndex = r.i32();
    mesh.unknownA = r.i32();
    mesh.renderModeRaw = r.i32();
    mesh.renderMode = render_mode_from_id(mesh.renderModeRaw);
    if (!r.ok()) return false;
    if (!r.skip(start + MSH_MESH_HEADER_SIZE - r.pos())) return false;

    if (mesh.numVertex < 0 || mesh.numIndex < 0) {
        r.fail("negative vertex/index count in mesh '" + mesh.meshName + "'");
        return false;
    }
    const auto num_vertex = static_cast<std::size_t>(mesh.numVertex);
    const auto num_index = static_cast<std::size_t>(mesh.numIndex);
    if (num_vertex > std::numeric_limits<std::size_t>::max() / 16 ||
        num_index > std::numeric_limits<std::size_t>::max() / 16) {
        r.fail("vertex/index count overflow in mesh '" + mesh.meshName + "'");
        return false;
    }

    MeshData& d = mesh.data;
    if (!r.read_i16_array(num_index, d.faceIndex)) return false;
    if (!r.read_f32_array(num_vertex * 3, d.vertexData)) return false;
    if (!r.read_f32_array(num_vertex * 3, d.normalData)) return false;
    if (!r.read_f32_array(num_vertex * 2, d.uvData)) return false;

    // reference: hasBones = msh.hasBones && renderMode >= TRIANGLES_ANIM(256) && renderMode < TRIANGLES_UNK(65536)
    const bool anim_render_mode = mesh.renderModeRaw >= 256 && mesh.renderModeRaw < 65536;
    const bool has_bones = msh_has_bones && anim_render_mode;
    d.hasBones = has_bones;

    if (mesh.renderMode == RenderMode::TrianglesUnk || mesh.renderMode == RenderMode::TriangleStripUnk) {
        if (!r.read_i32_array(num_vertex, d.unknownA)) return false;
        // boneIndex / boneWeight / boneNames stay empty, boneCount stays -1.
    } else if (has_bones) {
        if (!r.read_i16_array(num_vertex * 4, d.boneIndex)) return false;
        if (!r.read_f32_array(num_vertex * 4, d.boneWeight)) return false;
        d.boneCount = r.i32();
        if (!r.ok()) return false;
        if (d.boneCount < 0) {
            r.fail("negative boneCount in mesh '" + mesh.meshName + "'");
            return false;
        }
        const auto bone_count = static_cast<std::size_t>(d.boneCount);
        if (!r.need(static_cast<std::uint64_t>(bone_count) * MSH_BONE_NAME_SIZE)) return false;
        d.boneNames.reserve(bone_count);
        for (std::size_t i = 0; i < bone_count; ++i) {
            std::string name = r.fixed_nt(MSH_BONE_NAME_SIZE);
            if (!r.ok()) return false;
            d.boneNames.push_back(std::move(name));
        }
    }
    return r.ok();
}

} // namespace

RenderMode render_mode_from_id(std::int32_t id) noexcept {
    switch (id) {
        case 0: return RenderMode::Triangles;
        case 1: return RenderMode::TriangleStrip;
        case 256: return RenderMode::TrianglesAnim;
        case 257: return RenderMode::TriangleStripAnim;
        case 65536: return RenderMode::TrianglesUnk;
        case 65537: return RenderMode::TriangleStripUnk;
        default: return RenderMode::Unknown;
    }
}

std::string_view to_string(RenderMode mode) noexcept {
    switch (mode) {
        case RenderMode::Triangles: return "TRIANGLES";
        case RenderMode::TriangleStrip: return "TRIANGLE_STRIP";
        case RenderMode::TrianglesAnim: return "TRIANGLES_ANIM";
        case RenderMode::TriangleStripAnim: return "TRIANGLE_STRIP_ANIM";
        case RenderMode::TrianglesUnk: return "TRIANGLES_UNK";
        case RenderMode::TriangleStripUnk: return "TRIANGLE_STRIP_UNK";
        default: return "UNKNOWN";
    }
}

bool is_triangle_strip(RenderMode mode) noexcept {
    return mode == RenderMode::TriangleStrip || mode == RenderMode::TriangleStripAnim ||
           mode == RenderMode::TriangleStripUnk;
}

int face_count(std::size_t numIndices, RenderMode mode) noexcept {
    if (is_triangle_strip(mode))
        return numIndices >= 2 ? static_cast<int>(numIndices - 2) : 0;
    return static_cast<int>(numIndices / 3);
}

bool parse_msh(std::span<const std::uint8_t> bytes, Msh& out, std::string* error) {
    out = Msh{};
    auto fail = [&](std::string msg) {
        out = Msh{};
        if (error) *error = std::move(msg);
        return false;
    };

    if (bytes.empty()) return fail("MSH: empty input");
    if (bytes.size() < MSH_HEADER_SIZE)
        return fail("MSH: truncated header (" + std::to_string(bytes.size()) + " bytes, need " +
                    std::to_string(MSH_HEADER_SIZE) + ")");

    Reader r(bytes);
    MshHeader h;
    h.name = r.fixed_nt(256);
    h.version = r.i32();
    h.numMesh = r.i32();
    h.unknownA = r.i32();
    h.unknownB = r.i32();
    for (float& f : h.boundingBox) f = r.f32();
    h.numBones = r.i32();
    h.unknownC = r.i32();
    h.numOther = r.i32();
    if (!r.ok()) return fail("MSH: " + r.problem());
    if (!r.skip(MSH_HEADER_SIZE - r.pos())) return fail("MSH: " + r.problem());

    if (h.numBones < 0) return fail("MSH: negative bone count " + std::to_string(h.numBones));
    if (h.numMesh < 0) return fail("MSH: negative mesh count " + std::to_string(h.numMesh));

    const auto num_bones = static_cast<std::size_t>(h.numBones);
    const auto num_mesh = static_cast<std::size_t>(h.numMesh);
    if (num_bones > r.remaining() / MSH_BONE_STRIDE)
        return fail("MSH: bone table (" + std::to_string(num_bones) + " bones) exceeds input size");
    if (num_mesh > r.remaining() / MSH_MESH_HEADER_SIZE)
        return fail("MSH: mesh table (" + std::to_string(num_mesh) + " meshes) exceeds input size");

    std::vector<Bone> bones;
    bones.reserve(num_bones);
    for (std::size_t i = 0; i < num_bones; ++i) {
        Bone b;
        b.name = r.fixed_nt(MSH_BONE_NAME_SIZE);
        for (float& f : b.transformMatrix) f = r.f32();
        if (!r.ok()) return fail("MSH: truncated bone " + std::to_string(i) + " (" + r.problem() + ")");
        bones.push_back(std::move(b));
    }

    std::vector<Mesh> meshes;
    meshes.reserve(num_mesh);
    const bool has_bones = !bones.empty();
    for (std::size_t i = 0; i < num_mesh; ++i) {
        Mesh m;
        if (!parse_mesh(r, has_bones, m))
            return fail("MSH: mesh " + std::to_string(i) + ": " + r.problem());
        meshes.push_back(std::move(m));
    }

    out.header = std::move(h);
    out.bones = std::move(bones);
    out.meshes = std::move(meshes);
    out.consumed = r.pos();
    if (error) error->clear();
    return true;
}

std::vector<std::uint32_t> build_faces(const Mesh& mesh) {
    const MeshData& data = mesh.data;
    const std::vector<std::int16_t>& idx = data.faceIndex;
    const std::size_t num_verts = data.vertexData.size() / 3;
    const bool strip = is_triangle_strip(mesh.renderMode);

    std::vector<std::uint32_t> out;
    auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        out.push_back(a);
        out.push_back(b);
        out.push_back(c);
    };
    auto valid = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        return a < num_verts && b < num_verts && c < num_verts && a != b && b != c && a != c;
    };

    if (strip) {
        std::size_t start = 0;
        while (start < idx.size()) {
            std::size_t end = start;
            while (end < idx.size() && (static_cast<std::uint16_t>(idx[end])) != 0xFFFFu) ++end;
            for (std::size_t i = start; i + 2 < end; ++i) {
                const std::uint32_t a = static_cast<std::uint16_t>(idx[i]);
                const std::uint32_t b = static_cast<std::uint16_t>(idx[i + 1]);
                const std::uint32_t c = static_cast<std::uint16_t>(idx[i + 2]);
                if (!valid(a, b, c)) continue;
                // CEtMeshStream::Assign uses GLOBAL index parity (i & 1); 0xFFFF is a D3D
                // degenerate index that does not restart the winding parity.
                if ((i & 1u) == 0) add(a, b, c);
                else add(b, a, c);
            }
            start = end + 1;
        }
    } else {
        for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
            const std::uint32_t a = static_cast<std::uint16_t>(idx[i]);
            const std::uint32_t b = static_cast<std::uint16_t>(idx[i + 1]);
            const std::uint32_t c = static_cast<std::uint16_t>(idx[i + 2]);
            if (!valid(a, b, c)) continue;
            add(a, b, c);
        }
    }
    return out;
}

} // namespace dnt::viewers
