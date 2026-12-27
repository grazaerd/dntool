// Standalone tests for the MSH / SKN / ANI parsers, material resolution and skinning math
// (src/viewers/msh.*, skn.*, ani.*, skeleton.*, material.*).
//
// Build (from J:\dntool):
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\libdeflate ^
//       "J:\dntool\test\mesh_test.cpp" "J:\dntool\src\viewers\msh.cpp" "J:\dntool\src\viewers\skn.cpp" ^
//       "J:\dntool\src\viewers\ani.cpp" "J:\dntool\src\viewers\skeleton.cpp" "J:\dntool\src\viewers\material.cpp" ^
//       "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
//       "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\libdeflate\libdeflate.a" ^
//       -o "J:\dntool\test\mesh_test.exe"
//
// Fixtures are read from L:\DragonNest\Resource*.pak (override directory with DN_PAK_DIR):
//   Resource08: compound archer.ani, warrior.msh, warrior.skn
//   Resource11: archer.msh, archer.skn
//   Resource25: cash_wing_solareclipse.{msh,skn,ani}
//   Resource26: zero-length tombstone (archer_normal.ani)
//   Resource28: wa_skill3.ani
//   Resource31: archer_normal.ani
// Reference skinning values were produced by the SkeletalAnimator.

#include "viewers/msh.hpp"
#include "viewers/skn.hpp"
#include "viewers/ani.hpp"
#include "viewers/skeleton.hpp"
#include "viewers/material.hpp"
#include "pak/pak_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace dnt::viewers;

namespace {

int g_checks = 0;
int g_failures = 0;

void check_impl(bool ok, const char* expr, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

void check_near_impl(double got, double want, double tol, const char* what, int line)
{
    ++g_checks;
    if (!(std::fabs(got - want) <= tol)) {
        ++g_failures;
        std::printf("FAIL line %d: %s got=%.6f want=%.6f tol=%g\n", line, what, got, want, tol);
    }
}

#define CHECK_NEAR(got, want, tol) check_near_impl((got), (want), (tol), #got, __LINE__)

void check_vec_impl(const float* got, const float* want, int n, float tol, const char* what, int line)
{
    for (int i = 0; i < n; ++i) {
        ++g_checks;
        if (!(std::fabs(static_cast<double>(got[i]) - static_cast<double>(want[i])) <= tol)) {
            ++g_failures;
            std::printf("FAIL line %d: %s[%d] got=%.6f want=%.6f tol=%g\n", line, what, i,
                        static_cast<double>(got[i]), static_cast<double>(want[i]), tol);
        }
    }
}

#define CHECK_VEC(got, want, tol) check_vec_impl((got), (want), static_cast<int>(sizeof(want) / sizeof((want)[0])), (tol), #got, __LINE__)
#define CHECK_VECN(got, want, n, tol) check_vec_impl((got), (want), (n), (tol), #got, __LINE__)

void check_u32_vec_impl(const std::uint32_t* got, const std::uint32_t* want, int n, const char* what, int line)
{
    ++g_checks;
    for (int i = 0; i < n; ++i) {
        if (got[i] != want[i]) {
            ++g_failures;
            std::printf("FAIL line %d: %s[%d] got=%u want=%u\n", line, what, i, got[i], want[i]);
            return;
        }
    }
}

#define CHECK_U32VEC(got, want, n) check_u32_vec_impl((got), (want), (n), #got, __LINE__)

// ---------------------------------------------------------------------------------------
// Byte builder for synthetic files
// ---------------------------------------------------------------------------------------
struct Bytes {
    std::vector<std::uint8_t> b;

    void u8(std::uint32_t v) { b.push_back(static_cast<std::uint8_t>(v & 0xFFu)); }
    void u16(std::uint32_t v)
    {
        u8(v & 0xFFu);
        u8((v >> 8) & 0xFFu);
    }
    void i16(std::int32_t v) { u16(static_cast<std::uint32_t>(v) & 0xFFFFu); }
    void u32(std::uint32_t v)
    {
        u8(v & 0xFFu);
        u8((v >> 8) & 0xFFu);
        u8((v >> 16) & 0xFFu);
        u8((v >> 24) & 0xFFu);
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void f32(float f)
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &f, 4);
        u32(bits);
    }
    void zeros(std::size_t n) { b.insert(b.end(), n, 0); }
    void raw(const char* p, std::size_t n)
    {
        for (std::size_t i = 0; i < n; ++i) b.push_back(static_cast<std::uint8_t>(p[i]));
    }
    void fixed(std::string_view s, std::size_t size)
    {
        const std::size_t n = std::min(s.size(), size);
        for (std::size_t i = 0; i < n; ++i) b.push_back(static_cast<std::uint8_t>(s[i]));
        zeros(size - n);
    }
    void lp_nt(std::string_view s)
    {
        i32(static_cast<std::int32_t>(s.size() + 1));
        for (char c : s) b.push_back(static_cast<std::uint8_t>(c));
        u8(0);
    }
    void patch_i32(std::size_t off, std::int32_t v)
    {
        b[off] = static_cast<std::uint8_t>(v & 0xFF);
        b[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
        b[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
        b[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
    }
    bool parse_msh_ok(Msh& out, std::string* err = nullptr) const { return parse_msh(b, out, err); }
    bool parse_skn_ok(Skn& out, std::string* err = nullptr) const { return parse_skn(b, out, err); }
    bool parse_ani_ok(Ani& out, std::string* err = nullptr) const { return parse_ani(b, out, err); }
};

std::vector<std::uint8_t> truncated(const std::vector<std::uint8_t>& v, std::size_t n)
{
    return std::vector<std::uint8_t>(v.begin(), v.begin() + std::min(n, v.size()));
}

// ---------------------------------------------------------------------------------------
// Synthetic MSH builders
// ---------------------------------------------------------------------------------------
Bytes make_minimal_static_msh()
{
    Bytes x;
    x.fixed("Eternity Engine Mesh File 0.1", 256);
    x.i32(12); // version
    x.i32(1);  // numMesh
    x.i32(1);  // unknownA
    x.i32(0);  // unknownB
    for (int i = 0; i < 6; ++i) x.f32(0.0f);
    x.i32(0); // numBones
    x.i32(0); // unknownC
    x.i32(0); // numOther
    x.zeros(1024 - x.b.size());

    // Mesh header (1024 bytes)
    x.fixed("Scene Root", 256);
    x.fixed("Tri", 256);
    x.i32(3); // numVertex
    x.i32(3); // numIndex
    x.i32(0); // unknownA
    x.i32(0); // renderMode = TRIANGLES
    x.zeros(1024 - 256 - 256 - 16);
    // face indices
    x.i16(0);
    x.i16(1);
    x.i16(2);
    // positions, normals, uvs
    for (float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f}) x.f32(v);
    for (float v : {0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f}) x.f32(v);
    for (float v : {0.f, 0.f, 1.f, 0.f, 0.f, 1.f}) x.f32(v);
    return x;
}

// Minimal valid v10 / v11 ANI with one root bone and one animation.
Bytes make_v10_ani()
{
    Bytes x;
    x.fixed("Eternity Engine Ani File 0.1", 256);
    x.i32(10); // version
    x.i32(1);  // numBones
    x.i32(1);  // numAnimations
    x.zeros(768 - 12);
    x.fixed("TestAnim", 256);
    x.i32(10); // numFrames
    x.fixed("Root", 256);
    x.fixed("Scene Root", 768);
    // initial position / rotation / scaling
    for (float v : {1.f, 2.f, 3.f}) x.f32(v);
    for (float v : {0.f, 0.f, 0.f, 1.f}) x.f32(v);
    for (float v : {1.f, 1.f, 1.f}) x.f32(v);
    // translations (v10: int32 frame)
    x.i32(2);
    x.i32(0); for (float v : {0.f, 0.f, 0.f}) x.f32(v);
    x.i32(10); for (float v : {5.f, 6.f, 7.f}) x.f32(v);
    // rotations
    x.i32(2);
    x.i32(0); for (float v : {0.f, 0.f, 0.f, 1.f}) x.f32(v);
    const float s45 = std::sin(3.14159265358979323846f / 4.0f);
    const float c45 = std::cos(3.14159265358979323846f / 4.0f);
    x.i32(10); for (float v : {0.f, 0.f, s45, c45}) x.f32(v);
    // scales
    x.i32(1);
    x.i32(0); for (float v : {1.f, 2.f, 3.f}) x.f32(v);
    return x;
}

Bytes make_v11_ani()
{
    Bytes x;
    x.fixed("Eternity Engine Ani File 0.1", 256);
    x.i32(11);
    x.i32(1);
    x.i32(1);
    x.zeros(768 - 12);
    x.fixed("V11Anim", 256);
    x.i32(20);
    x.fixed("Root", 256);
    x.fixed("", 768);
    for (float v : {0.f, 10.f, 0.f}) x.f32(v);
    for (float v : {0.f, 0.f, 0.f, 1.f}) x.f32(v);
    for (float v : {1.f, 1.f, 1.f}) x.f32(v);
    // translations
    x.i32(2);
    x.u16(0); for (float v : {0.f, 10.f, 0.f}) x.f32(v);
    x.u16(20); for (float v : {100.f, 12.f, -100.f}) x.f32(v);
    // rotations: signed short / 32767
    x.i32(1);
    x.u16(0);
    x.i16(-32767);
    x.i16(-16384);
    x.i16(0);
    x.i16(32767);
    // scales: none
    x.i32(0);
    return x;
}

// ---------------------------------------------------------------------------------------
// Mesh evaluation helper
// ---------------------------------------------------------------------------------------
struct EvalResult {
    std::vector<DeformedMesh> meshes;
    double max_disp = 0.0;
    double avg_disp = 0.0;
    float mn[3] = {0.f, 0.f, 0.f};
    float mx[3] = {0.f, 0.f, 0.f};
    std::size_t num_verts = 0;
    bool all_finite = true;
};

EvalResult evaluate(const Msh& msh, const std::vector<Mat4>& skin)
{
    EvalResult r;
    r.mn[0] = r.mn[1] = r.mn[2] = std::numeric_limits<float>::infinity();
    r.mx[0] = r.mx[1] = r.mx[2] = -std::numeric_limits<float>::infinity();
    r.meshes = deform_all(msh, skin);
    double sum = 0.0;
    for (std::size_t mi = 0; mi < msh.meshes.size(); ++mi) {
        const std::vector<float>& orig = msh.meshes[mi].data.vertexData;
        const DeformedMesh& dm = r.meshes[mi];
        for (std::size_t i = 0; i + 2 < orig.size(); i += 3) {
            const float x = dm.positions[i], y = dm.positions[i + 1], z = dm.positions[i + 2];
            const float nx = dm.normals[i], ny = dm.normals[i + 1], nz = dm.normals[i + 2];
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
                !std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz))
                r.all_finite = false;
            r.mn[0] = std::min(r.mn[0], x); r.mn[1] = std::min(r.mn[1], y); r.mn[2] = std::min(r.mn[2], z);
            r.mx[0] = std::max(r.mx[0], x); r.mx[1] = std::max(r.mx[1], y); r.mx[2] = std::max(r.mx[2], z);
            const double dx = static_cast<double>(x) - orig[i];
            const double dy = static_cast<double>(y) - orig[i + 1];
            const double dz = static_cast<double>(z) - orig[i + 2];
            const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
            r.max_disp = std::max(r.max_disp, d);
            sum += d;
            ++r.num_verts;
        }
    }
    r.avg_disp = r.num_verts ? sum / static_cast<double>(r.num_verts) : 0.0;
    return r;
}

EvalResult evaluate(const Msh& msh, const Ani& ani, int anim_index, float frame)
{
    const std::vector<Mat4> skin = compute_skin_matrices(msh, &ani, anim_index, frame);
    return evaluate(msh, skin);
}

void check_eval_summary(const EvalResult& r, double max_disp, double avg_disp, const float bounds[6], float tol = 0.02f)
{
    CHECK(r.all_finite);
    CHECK_NEAR(r.max_disp, max_disp, tol);
    CHECK_NEAR(r.avg_disp, avg_disp, tol);
    CHECK_VECN(r.mn, bounds, 3, tol);
    CHECK_VECN(r.mx, bounds + 3, 3, tol);
}

void check_skin(const std::vector<Mat4>& skin, std::size_t idx, const float* want, float tol = 1e-3f)
{
    CHECK(idx < skin.size());
    if (idx < skin.size()) CHECK_VECN(skin[idx].data(), want, 16, tol);
}

void check_vertex(const EvalResult& r, std::size_t mesh, std::size_t vert, const float* want_pos, const float* want_nrm)
{
    CHECK(mesh < r.meshes.size());
    if (mesh >= r.meshes.size()) return;
    const DeformedMesh& dm = r.meshes[mesh];
    CHECK(vert * 3 + 2 < dm.positions.size());
    if (vert * 3 + 2 >= dm.positions.size()) return;
    CHECK_VECN(&dm.positions[vert * 3], want_pos, 3, 5e-3f);
    CHECK_VECN(&dm.normals[vert * 3], want_nrm, 3, 5e-3f);
}

// ---------------------------------------------------------------------------------------
// A. Math unit tests
// ---------------------------------------------------------------------------------------
void test_math()
{
    std::printf("\n== A. Math / sampling unit tests ==\n");

    // Identity and multiply order (row-vector: (p*A)*B == p*(A*B)).
    Mat4 id = mat_identity();
    Mat4 t1 = id, t2 = id;
    t1[12] = 1.f; t1[13] = 2.f; t1[14] = 3.f;
    t2[12] = 10.f; t2[13] = 20.f; t2[14] = 30.f;
    Mat4 prod = mat_mul(t1, t2);
    Mat4 want = id;
    want[12] = 11.f; want[13] = 22.f; want[14] = 33.f;
    CHECK_VECN(prod.data(), want.data(), 16, 1e-6f);
    Mat4 mid = mat_mul(t1, id);
    CHECK_VECN(mid.data(), t1.data(), 16, 1e-6f);
    Vec3 p{1.f, 1.f, 1.f};
    Vec3 tp = mat_transform_point(t1, p);
    CHECK_NEAR(tp[0], 2.f, 1e-6f);
    CHECK_NEAR(tp[1], 3.f, 1e-6f);
    CHECK_NEAR(tp[2], 4.f, 1e-6f);

    // TRS: identity rotation with scale + translation.
    Mat4 trs = mat_trs({5.f, 6.f, 7.f}, {0.f, 0.f, 0.f, 1.f}, {2.f, 3.f, 4.f});
    const float want_trs[16] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 5, 6, 7, 1};
    CHECK_VEC(trs.data(), want_trs, 1e-6f);

    // Quaternion 90 deg about Z: row-vector (1,0,0) -> (0,1,0).
    const float s45 = std::sin(3.14159265358979323846f / 4.0f);
    const float c45 = std::cos(3.14159265358979323846f / 4.0f);
    Quat qz{0.f, 0.f, s45, c45};
    Mat4 r = mat_trs({0.f, 0.f, 0.f}, qz, {1.f, 1.f, 1.f});
    const float want_r[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK_VEC(r.data(), want_r, 1e-6f);
    Vec3 rp = mat_transform_point(r, {1.f, 0.f, 0.f});
    CHECK_NEAR(rp[0], 0.f, 1e-6f);
    CHECK_NEAR(rp[1], 1.f, 1e-6f);
    CHECK_NEAR(rp[2], 0.f, 1e-6f);
    Vec3 qp = quat_rotate(qz, {1.f, 0.f, 0.f});
    CHECK_NEAR(qp[0], 0.f, 1e-5f);
    CHECK_NEAR(qp[1], 1.f, 1e-5f);
    CHECK_NEAR(qp[2], 0.f, 1e-5f);

    // TRS scale applies per rotation row in row-vector convention: S*R*T.
    Mat4 srt = mat_trs({10.f, 20.f, 30.f}, qz, {2.f, 3.f, 4.f});
    Vec3 srtp = mat_transform_point(srt, {1.f, 0.f, 0.f});
    // Row 0 of the rotation is scaled by scl.x (row-vector S*R*T): (1,0,0) -> (0, 2, 0) + pos.
    CHECK_NEAR(srtp[0], 10.f, 1e-5f);
    CHECK_NEAR(srtp[1], 20.f + 2.f, 1e-5f);
    CHECK_NEAR(srtp[2], 30.f, 1e-5f);

    // Normalize.
    Quat nq = quat_normalize({0.f, 0.f, 0.70710678f, 0.70710678f});
    CHECK_NEAR(nq[2], 0.70710678f, 1e-6f);
    CHECK_NEAR(nq[3], 0.70710678f, 1e-6f);
    CHECK_NEAR(quat_dot(nq, nq), 1.f, 1e-6f);
    Quat zq = quat_normalize({0.f, 0.f, 0.f, 0.f});
    CHECK_NEAR(zq[3], 1.f, 1e-6f);

    // Slerp identity -> 90 deg Z at t=0.5 == 45 deg Z quaternion.
    Quat q45{0.f, 0.f, std::sin(3.14159265358979323846f / 8.0f), std::cos(3.14159265358979323846f / 8.0f)};
    Quat half = quat_slerp({0.f, 0.f, 0.f, 1.f}, qz, 0.5f);
    CHECK_NEAR(half[0], q45[0], 1e-6f);
    CHECK_NEAR(half[1], q45[1], 1e-6f);
    CHECK_NEAR(half[2], q45[2], 1e-6f);
    CHECK_NEAR(half[3], q45[3], 1e-6f);
    CHECK_NEAR(quat_dot(half, half), 1.f, 1e-6f);

    // Shortest-path sign flip: slerp(a, -b, t) == slerp(a, b, t).
    Quat neg_b{-qz[0], -qz[1], -qz[2], -qz[3]};
    Quat half_neg = quat_slerp({0.f, 0.f, 0.f, 1.f}, neg_b, 0.5f);
    CHECK_VECN(half_neg.data(), half.data(), 4, 1e-6f);

    // Endpoints.
    Quat s0 = quat_slerp({0, 0, 0, 1}, qz, 0.0f);
    Quat s1 = quat_slerp({0, 0, 0, 1}, qz, 1.0f);
    CHECK_NEAR(s0[3], 1.f, 1e-6f);
    CHECK_NEAR(s1[2], qz[2], 1e-6f);
    CHECK_NEAR(s1[3], qz[3], 1e-6f);

    // nlerp fallback (dot > 0.9995): result is linear interpolation, not normalized.
    Quat a{0.01f, 0.f, 0.f, 1.f};
    Quat b{-0.01f, 0.f, 0.f, 1.f};
    Quat nl = quat_slerp(a, b, 0.25f);
    CHECK_NEAR(nl[0], 0.01f * 0.75f + (-0.01f) * 0.25f, 1e-6f);
    CHECK_NEAR(nl[3], 1.f, 1e-6f);
    CHECK(quat_dot(a, b) > 0.9995f);

    // normalize_bone_name
    CHECK(normalize_bone_name("  Bip01 L Hand\x00 ") == "bip01 l hand");
    CHECK(normalize_bone_name("") == "");

    // sample_vec3
    const Vec3 init{9.f, 9.f, 9.f};
    const std::vector<std::uint32_t> frames{0, 10};
    const std::vector<Vec3> vals{{0.f, 0.f, 0.f}, {100.f, 50.f, -20.f}};
    Vec3 sv = sample_vec3(init, {}, {}, 3.f);
    CHECK_VECN(sv.data(), init.data(), 3, 1e-6f);
    sv = sample_vec3(init, frames, vals, -5.f);
    CHECK_NEAR(sv[0], 0.f, 1e-6f);
    sv = sample_vec3(init, frames, vals, 2.5f);
    CHECK_NEAR(sv[0], 25.f, 1e-6f);
    CHECK_NEAR(sv[1], 12.5f, 1e-6f);
    CHECK_NEAR(sv[2], -5.f, 1e-6f);
    sv = sample_vec3(init, frames, vals, 100.f);
    CHECK_NEAR(sv[0], 100.f, 1e-6f);
    CHECK_NEAR(sv[2], -20.f, 1e-6f);

    // sample_quat_slerp
    const std::vector<std::uint32_t> qframes{5, 15};
    const std::vector<Quat> qvals{{0.f, 0.f, 0.f, 1.f}, qz};
    Quat qs = sample_quat_slerp({0, 1, 0, 0}, {}, {}, 0.f);
    CHECK_NEAR(qs[1], 1.f, 1e-6f);
    qs = sample_quat_slerp({0, 1, 0, 0}, qframes, qvals, 10.f); // halfway frame 5..15 -> 45 deg
    CHECK_NEAR(qs[2], q45[2], 1e-6f);
    CHECK_NEAR(qs[3], q45[3], 1e-6f);
    qs = sample_quat_slerp({0, 1, 0, 0}, qframes, qvals, 100.f);
    CHECK_NEAR(qs[2], qz[2], 1e-6f);

    // build_faces: triangle list skips degenerate/out-of-range.
    {
        Mesh m;
        m.renderMode = RenderMode::Triangles;
        m.data.vertexData = std::vector<float>(12 * 3, 0.f); // 12 verts
        m.data.faceIndex = {0, 1, 2, 2, 2, 3, 3, 4, 99};
        m.numVertex = 12;
        m.numIndex = static_cast<int>(m.data.faceIndex.size());
        auto faces = build_faces(m);
        const std::uint32_t want_faces[] = {0, 1, 2};
        CHECK(faces.size() == 3);
        if (faces.size() == 3) CHECK_U32VEC(faces.data(), want_faces, 3);
    }
    // build_faces: strip with 0xFFFF break and GLOBAL parity; degenerate skipped.
    {
        Mesh m;
        m.renderMode = RenderMode::TriangleStripAnim;
        m.data.vertexData = std::vector<float>(10 * 3, 0.f);
        m.data.faceIndex = {0, 1, 2, 3, -1, 4, 5, 6, 1};
        m.numVertex = 10;
        auto faces = build_faces(m);
        // indices: [0,1,2,3] -> tris (0,1,2), (2,1,3); then [4,5,6,1]:
        //   i=5 (odd)  -> (5,4,6)
        //   i=6 (even) -> (4,5,6)? no, triple (idx6,idx7,idx8)=(5,6,1) even -> (5,6,1)
        const std::uint32_t want_faces[] = {0, 1, 2, 2, 1, 3, 5, 4, 6, 5, 6, 1};
        CHECK(faces.size() == 12);
        if (faces.size() == 12) CHECK_U32VEC(faces.data(), want_faces, 12);
    }
    CHECK(render_mode_from_id(257) == RenderMode::TriangleStripAnim);
    CHECK(render_mode_from_id(65537) == RenderMode::TriangleStripUnk);
    CHECK(render_mode_from_id(42) == RenderMode::Unknown);
    CHECK(face_count(11121, RenderMode::TriangleStripAnim) == 11119);
    CHECK(face_count(576, RenderMode::TrianglesAnim) == 192);
}

// ---------------------------------------------------------------------------------------
// B. Synthetic parser tests (ANI v10/v11/compound, static MSH, SKN header-only)
// ---------------------------------------------------------------------------------------
void test_synthetic_parsers()
{
    std::printf("\n== B. Synthetic parser tests (ANI v10/v11/compound, MSH static, SKN) ==\n");

    // --- ANI v10 ---
    {
        Bytes x = make_v10_ani();
        Ani ani;
        std::string err = "sentinel";
        bool ok = parse_ani(x.b, ani, &err);
        if (!ok) std::printf("  v10 synthetic parse error: %s\n", err.c_str());
        CHECK(ok);
        CHECK(err.empty());
        if (ok) {
            CHECK(!ani.compound);
            CHECK(ani.consumed == x.b.size());
            CHECK(ani.header.version == 10);
            CHECK(ani.header.numBones == 1);
            CHECK(ani.header.numAnimations == 1);
            CHECK(ani.animations.size() == 1);
            CHECK(ani.animations[0].name == "TestAnim");
            CHECK(ani.animations[0].numFrames == 10);
            CHECK(ani.animationData.size() == 1);
            const AniBoneData& b = ani.animationData[0];
            CHECK(b.boneName == "Root");
            CHECK(b.parentBone == "Scene Root");
            CHECK(b.aniData.size() == 1);
            const AniBoneDataAniData& d = b.aniData[0];
            const float want_ipos[] = {1.f, 2.f, 3.f};
            const float want_irot[] = {0.f, 0.f, 0.f, 1.f};
            const float want_iscl[] = {1.f, 1.f, 1.f};
            CHECK_VEC(d.initialPosition.data(), want_ipos, 1e-6f);
            CHECK_VEC(d.initialRotation.data(), want_irot, 1e-6f);
            CHECK_VEC(d.initialScaling.data(), want_iscl, 1e-6f);
            CHECK(d.translationFrames.size() == 2);
            CHECK(d.translationFrames[0] == 0 && d.translationFrames[1] == 10);
            CHECK(d.translationTransformations.size() == 2);
            CHECK_NEAR(d.translationTransformations[1][2], 7.f, 1e-6f);
            CHECK(d.rotationFrames.size() == 2);
            CHECK(d.rotationFrames[1] == 10);
            CHECK(d.rotationTransformations.size() == 2);
            CHECK_NEAR(d.rotationTransformations[1][3], std::cos(3.14159265358979323846f / 4.0f), 1e-6f);
            CHECK(d.scalingFrames.size() == 1);
            CHECK(d.scalingFrames[0] == 0);
            CHECK(d.scalingTransformations.size() == 1);
            CHECK_NEAR(d.scalingTransformations[0][1], 2.f, 1e-6f);

            // Sampled world matrix at frame 5: sampled pos = (2.5, 3, 3.5). Root parent
            // "Scene Root" is not present -> root motion X/Z reset to initial (1, 3); Y keeps
            // the sampled 3.0. Rotation is 45 deg about Z (scale key x = 1).
            auto world = compute_world_matrices(ani, 0, 5.0f);
            CHECK(world.size() == 1);
            const Mat4& w = world["root"];
            CHECK_NEAR(w[12], 1.f, 1e-6f);
            CHECK_NEAR(w[13], 3.f, 1e-6f);
            CHECK_NEAR(w[14], 3.f, 1e-6f);
            // Halfway rotation 45 deg about Z.
            CHECK_NEAR(w[0], std::cos(3.14159265358979323846f / 4.0f), 1e-5f);
            CHECK_NEAR(w[1], std::sin(3.14159265358979323846f / 4.0f), 1e-5f);
        }
    }

    // --- ANI v11 + root motion removal through compute_skin_matrices ---
    {
        Bytes x = make_v11_ani();
        Ani ani;
        std::string err;
        bool ok = parse_ani(x.b, ani, &err);
        if (!ok) std::printf("  v11 synthetic parse error: %s\n", err.c_str());
        CHECK(ok);
        if (ok) {
            CHECK(ani.consumed == x.b.size());
            CHECK(ani.header.version == 11);
            CHECK(ani.animations[0].name == "V11Anim");
            const AniBoneDataAniData& d = ani.animationData[0].aniData[0];
            CHECK(d.translationFrames.size() == 2);
            CHECK(d.translationFrames[1] == 20);
            CHECK(d.rotationFrames.size() == 1);
            CHECK(d.rotationTransformations.size() == 1);
            CHECK_NEAR(d.rotationTransformations[0][0], -1.f, 1e-6f);
            CHECK_NEAR(d.rotationTransformations[0][1], -16384.f / 32767.f, 1e-6f);
            CHECK_NEAR(d.rotationTransformations[0][2], 0.f, 1e-6f);
            CHECK_NEAR(d.rotationTransformations[0][3], 1.f, 1e-6f);
            CHECK(d.scalingFrames.empty());

            Msh msh;
            msh.bones.resize(1);
            msh.bones[0].name = "Root";
            msh.bones[0].transformMatrix = mat_identity();
            const std::vector<Mat4> skin = compute_skin_matrices(msh, &ani, 0, 10.0f);
            CHECK(skin.size() == 1);
            // At frame 10: sampled pos = (50, 11, -50), root X/Z reset to initial (0, 0).
            CHECK_NEAR(skin[0][12], 0.f, 1e-5f);
            CHECK_NEAR(skin[0][13], 11.f, 1e-5f);
            CHECK_NEAR(skin[0][14], 0.f, 1e-5f);

            // Null Ani / compound / negative anim index -> identity skin matrices.
            const std::vector<Mat4> none = compute_skin_matrices(msh, nullptr, 0, 0.f);
            CHECK(none.size() == 1);
            const Mat4 ident = mat_identity();
            CHECK_VECN(none[0].data(), ident.data(), 16, 0.f);
            const std::vector<Mat4> neg = compute_skin_matrices(msh, &ani, -1, 0.f);
            CHECK_VECN(neg[0].data(), ident.data(), 16, 0.f);
            // Out-of-range animation index clamps to 0.
            const std::vector<Mat4> clamp = compute_skin_matrices(msh, &ani, 99, 0.f);
            CHECK_NEAR(clamp[0][13], 10.f, 1e-5f);
            CHECK_NEAR(clamp[0][12], 0.f, 1e-5f);
        }
    }

    // --- Compound ANI playlist ---
    {
        // The first 24 bytes (magic check window) are part of the playlist text, as in the reference.
        Bytes x;
        x.raw("very_long_first_child.ani\r\nB.ani\r\n", 33);
        Ani ani;
        std::string err;
        bool ok = parse_ani(x.b, ani, &err);
        CHECK(ok);
        if (ok) {
            CHECK(ani.compound);
            CHECK(ani.consumed == x.b.size());
            CHECK(ani.childAnis.size() == 2);
            if (ani.childAnis.size() == 2) {
                CHECK(ani.childAnis[0] == "very_long_first_child.ani");
                CHECK(ani.childAnis[1] == "B.ani");
            }
            CHECK(compute_world_matrices(ani, 0, 0.f).empty());
        }
        // Interior blank line is preserved (split semantics); trailing empties dropped.
        Bytes y;
        y.raw("very_long_first_child.ani\n\nB.ani\n", 32);
        Ani ani2;
        ok = parse_ani(y.b, ani2, &err);
        CHECK(ok && ani2.compound && ani2.childAnis.size() == 3);
        if (ok && ani2.childAnis.size() == 3) CHECK(ani2.childAnis[1].empty());
    }

    // --- Minimal static MSH ---
    {
        Bytes x = make_minimal_static_msh();
        Msh msh;
        std::string err = "sentinel";
        bool ok = parse_msh(x.b, msh, &err);
        CHECK(ok);
        CHECK(err.empty());
        if (ok) {
            CHECK(msh.consumed == x.b.size());
            CHECK(msh.header.version == 12);
            CHECK(msh.bones.empty());
            CHECK(msh.meshes.size() == 1);
            const Mesh& m = msh.meshes[0];
            CHECK(m.meshName == "Tri");
            CHECK(m.sceneName == "Scene Root");
            CHECK(m.renderMode == RenderMode::Triangles);
            CHECK(m.numVertex == 3 && m.numIndex == 3);
            CHECK(m.data.faceIndex.size() == 3);
            CHECK(m.data.vertexData.size() == 9);
            CHECK(m.data.normalData.size() == 9);
            CHECK(m.data.uvData.size() == 6);
            CHECK(m.data.boneIndex.empty());
            CHECK(m.data.boneWeight.empty());
            CHECK(m.data.boneNames.empty());
            CHECK(m.data.boneCount == -1);
            CHECK(!m.data.hasBones);
            auto faces = build_faces(m);
            const std::uint32_t want_faces[] = {0, 1, 2};
            CHECK(faces.size() == 3);
            if (faces.size() == 3) CHECK_U32VEC(faces.data(), want_faces, 3);
            // Static skinning leaves vertices unchanged.
            EvalResult ev = evaluate(msh, compute_skin_matrices(msh, nullptr, 0, 0.f));
            CHECK_NEAR(ev.max_disp, 0.0, 1e-6);
            CHECK(ev.all_finite);
        }
    }

    // --- Header-only SKN (0 entries) ---
    {
        Bytes x;
        x.fixed("Eternity Engine Skin File 0.1", 256);
        x.fixed("Test.msh", 256);
        x.i32(10);
        x.i32(0);
        x.zeros(504);
        Skn skn;
        std::string err = "sentinel";
        bool ok = parse_skn(x.b, skn, &err);
        CHECK(ok);
        CHECK(err.empty());
        if (ok) {
            CHECK(skn.consumed == x.b.size());
            CHECK(skn.header == "Eternity Engine Skin File 0.1");
            CHECK(skn.mshFileName == "Test.msh");
            CHECK(skn.unknownA == 10);
            CHECK(skn.numEntries == 0);
            CHECK(skn.entries.empty());
        }
    }
}

// ---------------------------------------------------------------------------------------
// C. Negative / corrupt-input tests
// ---------------------------------------------------------------------------------------
#define EXPECT_FAIL(bytes, fn, out, what) \
    do { \
        std::string e_; \
        bool ok_ = fn((bytes), (out), &e_); \
        ++g_checks; \
        if (ok_ || e_.empty()) { ++g_failures; std::printf("FAIL line %d: expected failure for %s (ok=%d)\n", __LINE__, what, ok_ ? 1 : 0); } \
    } while (0)

void test_negative_inputs(const std::vector<std::uint8_t>& wing_msh, const std::vector<std::uint8_t>& wing_skn,
                          const std::vector<std::uint8_t>& wing_ani)
{
    std::printf("\n== C. Negative / corrupt input tests ==\n");
    Msh msh;
    Skn skn;
    Ani ani;

    // MSH
    EXPECT_FAIL(std::vector<std::uint8_t>{}, parse_msh, msh, "empty MSH");
    EXPECT_FAIL(truncated(wing_msh, 10), parse_msh, msh, "MSH 10 bytes");
    EXPECT_FAIL(truncated(wing_msh, 512), parse_msh, msh, "MSH 512 bytes");
    EXPECT_FAIL(truncated(wing_msh, 1024), parse_msh, msh, "MSH header only");
    EXPECT_FAIL(truncated(wing_msh, 1024 + 320), parse_msh, msh, "MSH header + 1 bone");
    EXPECT_FAIL(truncated(wing_msh, wing_msh.size() / 2), parse_msh, msh, "MSH half");
    EXPECT_FAIL(truncated(wing_msh, wing_msh.size() - 1), parse_msh, msh, "MSH minus 1 byte");
    {
        auto bad = wing_msh;
        bad[296] = 0xFF; bad[297] = 0xFF; bad[298] = 0xFF; bad[299] = 0x7F; // numBones = INT_MAX
        EXPECT_FAIL(bad, parse_msh, msh, "MSH numBones INT_MAX");
    }
    {
        auto bad = wing_msh;
        bad[296] = 0xFF; bad[297] = 0xFF; bad[298] = 0xFF; bad[299] = 0xFF; // numBones = -1
        EXPECT_FAIL(bad, parse_msh, msh, "MSH numBones -1");
    }
    {
        // Synthetic static MSH with absurd numVertex.
        Bytes x = make_minimal_static_msh();
        x.patch_i32(1024 + 256 + 256, 0x7FFFFFFF); // numVertex
        x.patch_i32(1024 + 256 + 256 + 4, 3);      // numIndex
        EXPECT_FAIL(x.b, parse_msh, msh, "MSH numVertex INT_MAX");
    }
    {
        Bytes x = make_minimal_static_msh();
        x.patch_i32(1024 + 256 + 256 + 4, 3); // sanity
        EXPECT_FAIL(truncated(x.b, x.b.size() - 1), parse_msh, msh, "minimal MSH minus 1");
    }

    // SKN
    EXPECT_FAIL(std::vector<std::uint8_t>{}, parse_skn, skn, "empty SKN");
    EXPECT_FAIL(truncated(wing_skn, 10), parse_skn, skn, "SKN 10 bytes");
    EXPECT_FAIL(truncated(wing_skn, 512), parse_skn, skn, "SKN 512 bytes");
    EXPECT_FAIL(truncated(wing_skn, 1023), parse_skn, skn, "SKN 1023 bytes");
    EXPECT_FAIL(truncated(wing_skn, wing_skn.size() / 2), parse_skn, skn, "SKN half");
    EXPECT_FAIL(truncated(wing_skn, wing_skn.size() - 1), parse_skn, skn, "SKN minus 1");
    {
        auto bad = wing_skn;
        bad[516] = 0xFF; bad[517] = 0xFF; bad[518] = 0xFF; bad[519] = 0x7F; // numEntries INT_MAX
        EXPECT_FAIL(bad, parse_skn, skn, "SKN numEntries INT_MAX");
    }
    {
        auto bad = wing_skn;
        // offset 1024: entryName 256, fx 256, unknownA 4, unknownB 508 -> numParams at 2048
        bad[2048] = 0xFF; bad[2049] = 0xFF; bad[2050] = 0xFF; bad[2051] = 0x7F;
        EXPECT_FAIL(bad, parse_skn, skn, "SKN numParams INT_MAX");
    }
    {
        // First param: LP name len at 2052, then name bytes, then type int32. Corrupt type.
        auto bad = wing_skn;
        const std::uint32_t name_len = static_cast<std::uint32_t>(bad[2052]) |
                                       (static_cast<std::uint32_t>(bad[2053]) << 8) |
                                       (static_cast<std::uint32_t>(bad[2054]) << 16) |
                                       (static_cast<std::uint32_t>(bad[2055]) << 24);
        const std::size_t type_off = 2052 + 4 + name_len;
        if (type_off + 4 <= bad.size()) {
            bad[type_off] = 99; bad[type_off + 1] = 0; bad[type_off + 2] = 0; bad[type_off + 3] = 0;
            EXPECT_FAIL(bad, parse_skn, skn, "SKN Unknown param type");
        } else {
            CHECK(false);
        }
    }
    {
        // Negative LP string length for first param name.
        auto bad = wing_skn;
        bad[2052] = 0xFF; bad[2053] = 0xFF; bad[2054] = 0xFF; bad[2055] = 0xFF;
        EXPECT_FAIL(bad, parse_skn, skn, "SKN negative LP length");
    }

    // ANI
    EXPECT_FAIL(std::vector<std::uint8_t>{}, parse_ani, ani, "empty ANI");
    EXPECT_FAIL(truncated(wing_ani, 10), parse_ani, ani, "ANI 10 bytes");
    EXPECT_FAIL(truncated(wing_ani, wing_ani.size() / 2), parse_ani, ani, "ANI half");
    EXPECT_FAIL(truncated(wing_ani, wing_ani.size() - 1), parse_ani, ani, "ANI minus 1");
    {
        Bytes x = make_v11_ani();
        x.patch_i32(256 + 0, 12); // unsupported version
        EXPECT_FAIL(x.b, parse_ani, ani, "ANI version 12");
    }
    {
        Bytes x = make_v11_ani();
        x.patch_i32(256 + 4, 0x7FFFFFFF); // numBones
        EXPECT_FAIL(x.b, parse_ani, ani, "ANI numBones INT_MAX");
    }
    {
        Bytes x = make_v11_ani();
        x.patch_i32(256 + 8, 0x7FFFFFFF); // numAnimations
        EXPECT_FAIL(x.b, parse_ani, ani, "ANI numAnimations INT_MAX");
    }
    {
        Bytes x = make_v10_ani();
        EXPECT_FAIL(truncated(x.b, x.b.size() - 1), parse_ani, ani, "v10 ANI minus 1");
        EXPECT_FAIL(truncated(x.b, 1024 + 256 + 4 + 256 + 768 + 40 + 4), parse_ani, ani, "v10 ANI truncated in keys");
    }
    {
        Bytes x = make_v11_ani();
        EXPECT_FAIL(truncated(x.b, x.b.size() - 1), parse_ani, ani, "v11 ANI minus 1");
    }
    // A 24-byte non-magic buffer is a (valid, empty) compound playlist, not an error.
    {
        std::vector<std::uint8_t> b(24, static_cast<std::uint8_t>('\n'));
        Ani empty_compound;
        std::string err = "sentinel";
        bool ok = parse_ani(b, empty_compound, &err);
        CHECK(ok);
        CHECK(ok && empty_compound.compound && empty_compound.childAnis.empty());
        CHECK(err.empty());
    }
}

// ---------------------------------------------------------------------------------------
// D. Fixture tests
// ---------------------------------------------------------------------------------------
std::vector<std::uint8_t> read_asset(const pak::PakFile& pf, std::string_view path)
{
    const pak::Entry* e = pf.find(path);
    if (e == nullptr) throw std::runtime_error("entry not found: " + std::string(path));
    return pf.readSubfile(*e);
}

pak::PakFile open_pak(const std::string& dir, int n)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s\\Resource%02d.pak", dir.c_str(), n);
    return pak::PakFile::open(buf);
}

void print_msh_summary(const char* label, const Msh& msh)
{
    std::size_t total_verts = 0, total_tris = 0;
    for (const Mesh& m : msh.meshes) {
        total_verts += static_cast<std::size_t>(m.numVertex);
        total_tris += build_faces(m).size() / 3;
    }
    std::printf("  %s MSH: name='%s' ver=%d meshes=%zu bones=%zu verts=%zu tris=%zu\n",
                label, msh.header.name.c_str(), msh.header.version, msh.meshes.size(), msh.bones.size(),
                total_verts, total_tris);
    for (std::size_t i = 0; i < msh.meshes.size(); ++i) {
        const Mesh& m = msh.meshes[i];
        std::printf("    mesh[%zu] '%s' nv=%d ni=%d mode=%d(%s) tris=%zu boneCount=%d\n", i,
                    m.meshName.c_str(), m.numVertex, m.numIndex, m.renderModeRaw,
                    std::string(to_string(m.renderMode)).c_str(), build_faces(m).size() / 3,
                    m.data.boneCount);
    }
}

void test_wing(const pak::PakFile& r25)
{
    std::printf("\n== D. Fixture: cash_wing_solareclipse (Resource25) ==\n");
    const auto msh_bytes = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.msh");
    const auto skn_bytes = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.skn");
    const auto ani_bytes = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.ani");

    Msh msh;
    std::string err = "sentinel";
    CHECK(msh_bytes.size() == 259094);
    CHECK(parse_msh(msh_bytes, msh, &err));
    CHECK(err.empty());
    CHECK(msh.consumed == msh_bytes.size());
    CHECK(msh.header.name == "Eternity Engine Mesh File 0.13");
    CHECK(msh.header.version == 13);
    CHECK(msh.header.numMesh == 1);
    CHECK(msh.header.numBones == 18);
    CHECK(msh.header.numOther == 0);
    CHECK(msh.bones.size() == 18);
    CHECK(msh.meshes.size() == 1);
    if (msh.meshes.size() == 1) {
        const Mesh& m = msh.meshes[0];
        CHECK(m.sceneName == "Scene Root");
        CHECK(m.meshName == "Cash_Wing_SolarEclipse");
        CHECK(m.numVertex == 4026);
        CHECK(m.numIndex == 11121);
        CHECK(m.renderModeRaw == 257);
        CHECK(m.renderMode == RenderMode::TriangleStripAnim);
        CHECK(m.data.vertexData.size() == 4026u * 3);
        CHECK(m.data.normalData.size() == 4026u * 3);
        CHECK(m.data.uvData.size() == 4026u * 2);
        CHECK(m.data.faceIndex.size() == 11121);
        CHECK(m.data.boneIndex.size() == 4026u * 4);
        CHECK(m.data.boneWeight.size() == 4026u * 4);
        CHECK(m.data.boneCount == 14);
        CHECK(m.data.boneNames.size() == 14);
        CHECK(m.data.unknownA.empty());
        CHECK(m.data.hasBones);
        CHECK(build_faces(m).size() / 3 == 6872);
    }
    print_msh_summary("wing", msh);

    Skn skn;
    err = "sentinel";
    CHECK(skn_bytes.size() == 2744);
    CHECK(parse_skn(skn_bytes, skn, &err));
    CHECK(err.empty());
    CHECK(skn.consumed == skn_bytes.size());
    CHECK(skn.header == "Eternity Engine Skin File 0.1");
    CHECK(skn.mshFileName == "Cash_Wing_SolarEclipse.msh");
    CHECK(skn.unknownA == 10);
    CHECK(skn.numEntries == 1);
    CHECK(skn.entries.size() == 1);
    if (skn.entries.size() == 1) {
        const SknEntry& e = skn.entries[0];
        CHECK(e.entryName == "Cash_Wing_SolarEclipse");
        CHECK(e.fxFileName == "DiffuseEmissiveGhostFire.fx");
        CHECK_NEAR(e.unknownA, 1.0, 1e-6);
        CHECK(e.unknownB[0] == 0);
        CHECK(e.numParams == 20);
        CHECK(e.parameters.size() == 20);
        const SknParameter* dt = e.findParam("g_DiffuseTex");
        CHECK(dt != nullptr && dt->type == SknParamType::String);
        if (dt) CHECK(dt->stringVal == "Cash_Wing_SolarEclipse.dds");
        const SknParameter* mt = e.findParam("g_MaskTex");
        CHECK(mt != nullptr && mt->type == SknParamType::String);
        if (mt) CHECK(mt->stringVal == "Cash_Wing_SolarEclipse_Mask.dds");
        const SknParameter* diff = e.findParam("g_MaterialDiffuse");
        CHECK(diff != nullptr && diff->type == SknParamType::Vec4);
        if (diff) {
            const float want_diff[] = {0.682f, 0.682f, 0.682f, 1.0f};
            CHECK_VEC(diff->vec4.data(), want_diff, 1e-5f);
        }
        const SknParameter* amb = e.findParam("g_MaterialAmbient");
        CHECK(amb != nullptr);
        if (amb) {
            const float want_amb[] = {0.682f, 0.682f, 0.682f, 1.0f};
            CHECK_VEC(amb->vec4.data(), want_amb, 1e-5f);
        }
        const SknParameter* rim = e.findParam("g_RimColor");
        CHECK(rim != nullptr);
        if (rim) {
            const float want_rim[] = {0.9647059f, 0.63529414f, 0.0f, 0.0f};
            CHECK_VEC(rim->vec4.data(), want_rim, 1e-5f);
        }
        const SknParameter* ei = e.findParam("g_EmisIntensity");
        CHECK(ei != nullptr && ei->type == SknParamType::Float);
        if (ei) CHECK_NEAR(ei->floatVal, 3.0, 1e-6);
        const SknParameter* gb = e.findParam("g_GlowBrightness");
        CHECK(gb != nullptr);
        if (gb) CHECK_NEAR(gb->floatVal, 1.5, 1e-6);
        CHECK(e.findParam("does_not_exist") == nullptr);
    }
    {
        const std::vector<MeshMaterial> mats = resolve_materials(msh, skn);
        CHECK(mats.size() == 1);
        if (mats.size() == 1) {
            const MeshMaterial& m = mats[0];
            CHECK(m.valid);
            CHECK(m.entryName == "Cash_Wing_SolarEclipse");
            CHECK(m.fxName == "DiffuseEmissiveGhostFire.fx");
            CHECK(m.diffuseTexName == "Cash_Wing_SolarEclipse.dds");
            CHECK(m.alpha == 1.0f);
            CHECK(!m.skipSubmesh);
            CHECK(m.alphaBlend); // "Ghost" shader
            CHECK(m.emissive);   // "Emissive" in fx name
            CHECK(!m.unlit);
            CHECK(m.hasAmbientParam);
            const float want_diff[] = {0.682f, 0.682f, 0.682f, 1.0f};
            CHECK_VEC(m.diffuse.data(), want_diff, 1e-5f);
            CHECK_VEC(m.ambient.data(), want_diff, 1e-5f);
        }
    }
    std::printf("  wing SKN: version=%d entries=%zu entry='%s' fx='%s' params=%zu tex='%s'\n",
                skn.unknownA, skn.entries.size(), skn.entries[0].entryName.c_str(),
                skn.entries[0].fxFileName.c_str(), skn.entries[0].parameters.size(),
                resolve_materials(msh, skn)[0].diffuseTexName.c_str());

    Ani ani;
    err = "sentinel";
    CHECK(ani_bytes.size() == 43864);
    CHECK(parse_ani(ani_bytes, ani, &err));
    CHECK(err.empty());
    CHECK(ani.consumed == ani_bytes.size());
    CHECK(!ani.compound);
    CHECK(ani.header.version == 11);
    CHECK(ani.header.numBones == 18);
    CHECK(ani.header.numAnimations == 1);
    CHECK(ani.animations.size() == 1);
    if (ani.animations.size() == 1) CHECK(ani.animations[0].numFrames == 161);
    CHECK(ani.animationData.size() == 18);
    std::printf("  wing ANI: ver=%d bones=%d anims=%d anim[0] frames=%d\n", ani.header.version,
                ani.header.numBones, ani.header.numAnimations,
                ani.animations.empty() ? 0 : ani.animations[0].numFrames);

    if (msh.meshes.size() != 1 || ani.animations.empty()) return;

    // Reference values from SkeletalAnimator (see file header).
    {
        EvalResult ev0 = evaluate(msh, ani, 0, 0.0f);
        const float b0[] = {-17.9642f, -22.3763f, 1.7511f, 32.0271f, 26.9783f, 51.2356f};
        check_eval_summary(ev0, 86.3985, 35.9727, b0);

        EvalResult ev10 = evaluate(msh, ani, 0, 10.0f);
        const float b10[] = {-17.3084f, -18.0022f, 1.7487f, 31.7908f, 24.3779f, 51.5981f};
        check_eval_summary(ev10, 86.7924, 35.8824, b10);

        const std::vector<Mat4> skin10 = compute_skin_matrices(msh, &ani, 0, 10.0f);
        CHECK(skin10.size() == 18);
        const float s0[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const float s1[16] = {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const float s5[16] = {-0.19500f, -0.35161f, -0.91561f, 0, 0.95640f, 0.13880f, -0.25699f, 0,
                              0.21744f, -0.92580f, 0.30922f, 0, -0.3184f, 1.2738f, -2.1924f, 1};
        const float s17[16] = {0.26646f, -0.23881f, 0.93379f, 0, 0.93881f, -0.15509f, -0.30756f, 0,
                               0.21827f, 0.95860f, 0.18287f, 0, -0.4027f, -2.9250f, -2.3596f, 1};
        check_skin(skin10, 0, s0);
        check_skin(skin10, 1, s1);
        check_skin(skin10, 5, s5);
        check_skin(skin10, 17, s17);

        const float p_v0[] = {19.4732f, 9.3730f, 10.9808f};
        const float n_v0[] = {0.61571f, 0.53396f, -0.57947f};
        const float p_v100[] = {1.1236f, -11.7781f, 22.7433f};
        const float n_v100[] = {-0.21185f, 0.06237f, 0.97531f};
        const float p_v1000[] = {-8.0836f, 9.0544f, 20.2101f};
        const float n_v1000[] = {-0.15275f, 0.95992f, -0.23500f};
        const float p_v4025[] = {-11.9021f, -11.8752f, 42.9757f};
        const float n_v4025[] = {-0.14236f, -0.28655f, 0.94743f};
        check_vertex(ev10, 0, 0, p_v0, n_v0);
        check_vertex(ev10, 0, 100, p_v100, n_v100);
        check_vertex(ev10, 0, 1000, p_v1000, n_v1000);
        check_vertex(ev10, 0, 4025, p_v4025, n_v4025);

        EvalResult ev60 = evaluate(msh, ani, 0, 60.0f);
        const float b60[] = {-13.7512f, -30.3744f, 1.3068f, 28.5967f, 35.3602f, 47.6676f};
        check_eval_summary(ev60, 84.1371, 36.2664, b60);

        EvalResult ev80 = evaluate(msh, ani, 0, 80.0f);
        const float b80[] = {-15.9111f, -40.3111f, 0.9586f, 28.7087f, 43.9927f, 44.5616f};
        check_eval_summary(ev80, 81.9456, 36.4922, b80);

        EvalResult ev_end = evaluate(msh, ani, 0, 160.5f);
        check_eval_summary(ev_end, 86.3985, 35.9727, b0);
        CHECK_NEAR(ev_end.max_disp, ev0.max_disp, 1e-4);
        CHECK_NEAR(ev_end.avg_disp, ev0.avg_disp, 1e-4);

        std::printf("  wing frames: f0 max=%.4f avg=%.4f | f10 max=%.4f avg=%.4f | f60 max=%.4f avg=%.4f | f80 max=%.4f avg=%.4f\n",
                    ev0.max_disp, ev0.avg_disp, ev10.max_disp, ev10.avg_disp, ev60.max_disp, ev60.avg_disp,
                    ev80.max_disp, ev80.avg_disp);
    }

    // Whole animation: every integer frame finite and produces finite bounds.
    {
        bool all_ok = true;
        double min_max = 1e30, max_max = 0.0;
        for (int f = 0; f <= 160; ++f) {
            EvalResult ev = evaluate(msh, ani, 0, static_cast<float>(f));
            if (!ev.all_finite || ev.num_verts != 4026) all_ok = false;
            min_max = std::min(min_max, ev.max_disp);
            max_max = std::max(max_max, ev.max_disp);
        }
        CHECK(all_ok);
        std::printf("  wing all 161 frames finite: %s (maxDisp range %.3f .. %.3f)\n", all_ok ? "yes" : "no", min_max, max_max);
    }
}

void test_archer(const pak::PakFile& r08, const pak::PakFile& r11, const pak::PakFile& r31)
{
    std::printf("\n== E. Fixture: archer (Resource11 msh/skn, Resource08 compound ani, Resource31 child ani) ==\n");
    const auto msh_bytes = read_asset(r11, "resource\\char\\player\\archer\\parts\\archer.msh");
    const auto skn_bytes = read_asset(r11, "resource\\char\\player\\archer\\parts\\archer.skn");
    const auto comp_bytes = read_asset(r08, "resource\\char\\player\\archer\\archer.ani");
    const auto ani_bytes = read_asset(r31, "resource\\char\\player\\archer\\archer_normal.ani");

    Msh msh;
    std::string err = "sentinel";
    CHECK(msh_bytes.size() == 138652);
    CHECK(parse_msh(msh_bytes, msh, &err));
    CHECK(err.empty());
    // MSH v12 files carry a 36-byte trailing footer that the Msh parser does not read
    // (the v13 wing MSH has no footer and is consumed exactly to EOF).
    CHECK(msh.consumed + 36 == msh_bytes.size());
    CHECK(msh.header.name == "Eternity Engine Mesh File 0.1");
    CHECK(msh.header.version == 12);
    CHECK(msh.header.numMesh == 6);
    CHECK(msh.header.numBones == 55);
    CHECK(msh.header.unknownA == 1);
    CHECK(msh.header.unknownC == 1);
    CHECK(msh.bones.size() == 55);
    CHECK(msh.meshes.size() == 6);
    if (msh.meshes.size() == 6) {
        const char* names[6] = {"Ar_Ropie_D01_Glove", "Ar_Ropie_D01_Body", "Ar_Head01",
                                "Ar_Ropie_D01_Boots", "Ar_Ropie_D01_Leg", "Ar_Hair01_Yellow"};
        const int verts[6] = {150, 383, 221, 250, 378, 235};
        const int indices[6] = {576, 1542, 708, 924, 1362, 1020};
        const int tris[6] = {192, 514, 236, 308, 454, 340};
        const int bone_counts[6] = {8, 15, 3, 8, 5, 4};
        for (int i = 0; i < 6; ++i) {
            const Mesh& m = msh.meshes[static_cast<std::size_t>(i)];
            CHECK(m.sceneName == "Scene Root");
            CHECK(m.meshName == names[i]);
            CHECK(m.numVertex == verts[i]);
            CHECK(m.numIndex == indices[i]);
            CHECK(m.renderModeRaw == 256);
            CHECK(m.renderMode == RenderMode::TrianglesAnim);
            CHECK(static_cast<int>(build_faces(m).size() / 3) == tris[i]);
            CHECK(static_cast<int>(m.data.boneNames.size()) == bone_counts[i]);
            CHECK(m.data.boneCount == bone_counts[i]);
            CHECK(m.data.boneIndex.size() == static_cast<std::size_t>(verts[i]) * 4);
            CHECK(m.data.boneWeight.size() == static_cast<std::size_t>(verts[i]) * 4);
            CHECK(m.data.boneNames.empty() == false);
            CHECK(m.data.hasBones);
        }
    }
    print_msh_summary("archer", msh);

    Skn skn;
    err = "sentinel";
    CHECK(skn_bytes.size() == 7970);
    CHECK(parse_skn(skn_bytes, skn, &err));
    CHECK(err.empty());
    CHECK(skn.consumed == skn_bytes.size());
    CHECK(skn.header == "Eternity Engine Skin File 0.1");
    CHECK(skn.mshFileName == "Archer.msh");
    CHECK(skn.unknownA == 10);
    CHECK(skn.numEntries == 6);
    CHECK(skn.entries.size() == 6);
    const char* tex_names[6] = {"Ar_Ropie_D01_Glove.dds", "Ar_Ropie_D01_Body.dds", "Ar_Head01.dds",
                                "Ar_Ropie_D01_Boots.dds", "Ar_Ropie_D01_Leg.dds", "Ar_Hair01_Yellow.dds"};
    const char* entry_names[6] = {"Ar_Ropie_D01_Glove", "Ar_Ropie_D01_Body", "Ar_Head01",
                                  "Ar_Ropie_D01_Boots", "Ar_Ropie_D01_Leg", "Ar_Hair01_Yellow"};
    if (skn.entries.size() == 6) {
        for (int i = 0; i < 6; ++i) {
            const SknEntry& e = skn.entries[static_cast<std::size_t>(i)];
            CHECK(e.entryName == entry_names[i]);
            CHECK(e.fxFileName == "Diffuse.fx");
            CHECK(e.parameters.size() == 3);
            const SknParameter* t = e.findParam("g_DiffuseTex");
            CHECK(t != nullptr && t->stringVal == tex_names[i]);
            CHECK(e.findParam("g_MaterialDiffuse") != nullptr);
            CHECK(e.findParam("g_MaterialAmbient") != nullptr);
            CHECK_NEAR(e.unknownA, 1.0, 1e-6);
        }
    }
    {
        const std::vector<MeshMaterial> mats = resolve_materials(msh, skn);
        CHECK(mats.size() == 6);
        for (std::size_t i = 0; i < mats.size() && i < 6; ++i) {
            const MeshMaterial& m = mats[i];
            CHECK(m.valid);
            CHECK(m.entryName == entry_names[i]);
            CHECK(m.fxName == "Diffuse.fx");
            CHECK(m.diffuseTexName == tex_names[i]);
            CHECK(m.hasAmbientParam);
            CHECK(!m.alphaBlend);
            CHECK(!m.unlit);
            CHECK(!m.emissive);
            CHECK(!m.skipSubmesh);
            CHECK_NEAR(m.alpha, 1.0, 1e-6);
            CHECK_NEAR(m.diffuse[0], 0.682, 1e-5);
            CHECK_NEAR(m.ambient[3], 1.0, 1e-5);
        }
        std::size_t textured = 0;
        for (const auto& m : mats) if (!m.diffuseTexName.empty()) ++textured;
        std::printf("  archer SKN: entries=%zu materials=%zu textures=%zu/6\n", skn.entries.size(), mats.size(), textured);
        CHECK(textured == 6);
    }

    // Compound playlist
    Ani comp;
    err = "sentinel";
    CHECK(comp_bytes.size() == 243);
    CHECK(parse_ani(comp_bytes, comp, &err));
    CHECK(err.empty());
    CHECK(comp.consumed == comp_bytes.size());
    CHECK(comp.compound);
    CHECK(comp.childAnis.size() == 13);
    if (comp.childAnis.size() == 13) {
        CHECK(comp.childAnis[0] == "Archer_Event.ani");
        CHECK(comp.childAnis[1] == "Archer_Login.ani");
        CHECK(comp.childAnis[2] == "Archer_Normal.ani");
        CHECK(comp.childAnis[12] == "Ar_Vehicle4.ani");
    }
    CHECK(compute_world_matrices(comp, 0, 0.f).empty());
    std::printf("  archer compound ANI: %zu children (", comp.childAnis.size());
    for (std::size_t i = 0; i < comp.childAnis.size(); ++i)
        std::printf("%s%s", i ? ", " : "", comp.childAnis[i].c_str());
    std::printf(")\n");

    // Child animation
    Ani ani;
    err = "sentinel";
    CHECK(ani_bytes.size() == 3064786);
    CHECK(parse_ani(ani_bytes, ani, &err));
    CHECK(err.empty());
    CHECK(ani.consumed == ani_bytes.size());
    CHECK(!ani.compound);
    CHECK(ani.header.version == 11);
    CHECK(ani.header.numBones == 55);
    CHECK(ani.header.numAnimations == 78);
    CHECK(ani.animations.size() == 78);
    CHECK(ani.animationData.size() == 55);
    if (ani.animations.size() == 78) {
        CHECK(ani.animations[0].name == "Ar_Glide_Go_Boost");
        CHECK(ani.animations[0].numFrames == 121);
        CHECK(ani.animations[24].name == "CH_Archer_10001_Normal_Stand");
        CHECK(ani.animations[24].numFrames == 71);
    }
    std::printf("  archer ANI: ver=%d bones=%d anims=%d anim[0]='%s'(%d f) anim[24]='%s'(%d f)\n",
                ani.header.version, ani.header.numBones, ani.header.numAnimations,
                ani.animations.empty() ? "" : ani.animations[0].name.c_str(),
                ani.animations.empty() ? 0 : ani.animations[0].numFrames,
                ani.animations.size() > 24 ? ani.animations[24].name.c_str() : "",
                ani.animations.size() > 24 ? ani.animations[24].numFrames : 0);

    if (msh.meshes.size() != 6 || ani.animations.size() != 78) return;

    // Reference values from SkeletalAnimator.
    {
        EvalResult ev0 = evaluate(msh, ani, 0, 0.0f);
        const float b0[] = {-41.1912f, 44.9575f, -53.4770f, 39.5880f, 96.8434f, 20.6976f};
        check_eval_summary(ev0, 83.8612, 28.6391, b0);

        const std::vector<Mat4> skin0 = compute_skin_matrices(msh, &ani, 0, 0.0f);
        CHECK(skin0.size() == 55);
        const float s0[16] = {-0.99590f, -0.03313f, 0.08412f, 0, 0.02272f, 0.80890f, 0.58750f, 0,
                              -0.08751f, 0.58701f, -0.80484f, 0, -1.2213f, 12.8224f, -31.4923f, 1};
        const float s5[16] = {-0.82233f, -0.55737f, -0.11449f, 0, 0.20615f, -0.47938f, 0.85306f, 0,
                              -0.53035f, 0.67789f, 0.50910f, 0, 12.7491f, 52.0823f, -50.4147f, 1};
        const float s17[16] = {-0.99940f, 0.03198f, 0.01306f, 0, 0.03315f, 0.78139f, 0.62316f, 0,
                               0.00972f, 0.62232f, -0.78199f, 0, -1.9454f, 14.4376f, -33.7447f, 1};
        check_skin(skin0, 0, s0);
        check_skin(skin0, 5, s5);
        check_skin(skin0, 17, s17, 2e-3f);

        const float p_m0v0[] = {-17.5975f, 72.8151f, 6.7759f};
        const float n_m0v0[] = {0.23502f, -0.20321f, -0.95051f};
        const float p_m0v149[] = {16.6703f, 73.2355f, 7.1510f};
        const float n_m0v149[] = {-0.96563f, -0.07906f, 0.24760f};
        const float p_m1v0[] = {0.2181f, 78.6056f, 7.7387f};
        const float n_m1v0[] = {0.00508f, 0.97166f, 0.23632f};
        const float p_m1v382[] = {2.3838f, 63.3342f, -7.4587f};
        const float n_m1v382[] = {-0.16540f, -0.98587f, 0.02652f};
        const float p_m2v220[] = {-7.7383f, 86.4129f, 10.4179f};
        const float n_m2v220[] = {0.59451f, 0.39053f, -0.70288f};
        const float p_m5v234[] = {3.1765f, 89.6002f, 18.8628f};
        const float n_m5v234[] = {-0.93920f, 0.34298f, 0.01662f};
        check_vertex(ev0, 0, 0, p_m0v0, n_m0v0);
        check_vertex(ev0, 0, 149, p_m0v149, n_m0v149);
        check_vertex(ev0, 1, 0, p_m1v0, n_m1v0);
        check_vertex(ev0, 1, 382, p_m1v382, n_m1v382);
        check_vertex(ev0, 2, 220, p_m2v220, n_m2v220);
        check_vertex(ev0, 5, 234, p_m5v234, n_m5v234);

        EvalResult ev155 = evaluate(msh, ani, 0, 15.5f);
        const float b155[] = {-21.6031f, 22.9608f, -33.0556f, 24.4363f, 115.0761f, 16.9657f};
        check_eval_summary(ev155, 67.0265, 29.6678, b155);

        // Ar_Glide_Go_Boost frame 60: root X/Z motion removed, Y kept (reference).
        EvalResult ev60 = evaluate(msh, ani, 0, 60.0f);
        const float b60[] = {-33.9983f, 55.2446f, -42.0879f, 34.8384f, 134.8634f, 16.6575f};
        check_eval_summary(ev60, 89.7807, 47.1701, b60);

        const auto world = compute_world_matrices(ani, 0, 60.0f);
        int root_count = 0;
        for (const AniBoneData& b : ani.animationData) {
            const std::string parent = normalize_bone_name(b.parentBone);
            const std::string self = normalize_bone_name(b.boneName);
            if (!parent.empty() && parent != self && world.count(parent)) continue;
            ++root_count;
            auto wi = world.find(self);
            CHECK(wi != world.end());
            if (wi != world.end()) {
                const std::array<float, 3>& init = b.aniData[0].initialPosition;
                CHECK_NEAR(wi->second[12], init[0], 1e-5);
                CHECK_NEAR(wi->second[14], init[2], 1e-5);
            }
        }
        CHECK(root_count > 0);
        std::printf("  archer frames: f0 max=%.4f avg=%.4f | f15.5 max=%.4f avg=%.4f | f60(Glide_Go_Boost) max=%.4f avg=%.4f; root bones checked=%d\n",
                    ev0.max_disp, ev0.avg_disp, ev155.max_disp, ev155.avg_disp, ev60.max_disp, ev60.avg_disp,
                    root_count);
    }
}

void test_warrior(const pak::PakFile& r08, const pak::PakFile& r28)
{
    std::printf("\n== F. Fixture: wa_skill3.ani (Resource28) + warrior (Resource08) ==\n");
    const auto ani_bytes = read_asset(r28, "resource\\char\\player\\warrior\\wa_skill3.ani");
    const auto msh_bytes = read_asset(r08, "resource\\char\\player\\warrior\\warrior.msh");
    const auto skn_bytes = read_asset(r08, "resource\\char\\player\\warrior\\warrior.skn");

    Ani ani;
    std::string err = "sentinel";
    CHECK(ani_bytes.size() == 5699630);
    CHECK(parse_ani(ani_bytes, ani, &err));
    CHECK(err.empty());
    CHECK(ani.consumed == ani_bytes.size());
    CHECK(!ani.compound);
    CHECK(ani.header.version == 11);
    CHECK(ani.header.numBones == 26);
    CHECK(ani.header.numAnimations == 173);
    CHECK(ani.animations.size() == 173);
    CHECK(ani.animationData.size() == 26);
    if (ani.animations.size() == 173) {
        CHECK(ani.animations[0].name == "Wa_Skill_TerminusEdge");
        CHECK(ani.animations[0].numFrames == 186);
        CHECK(ani.animations[141].name == "Wa_Skill_OverLine_Landing3");
        CHECK(ani.animations[141].numFrames == 96);
    }
    int overline = -1;
    for (std::size_t i = 0; i < ani.animations.size(); ++i)
        if (ani.animations[i].name == "Wa_Skill_OverLine_Landing3") overline = static_cast<int>(i);
    CHECK(overline == 141);
    std::printf("  wa_skill3 ANI: ver=%d bones=%d anims=%d OverLine_Landing3=[%d] frames=%d\n",
                ani.header.version, ani.header.numBones, ani.header.numAnimations, overline,
                overline >= 0 ? ani.animations[static_cast<std::size_t>(overline)].numFrames : 0);

    Msh msh;
    err = "sentinel";
    CHECK(msh_bytes.size() == 77912);
    CHECK(parse_msh(msh_bytes, msh, &err));
    CHECK(err.empty());
    CHECK(msh.consumed + 36 == msh_bytes.size()); // v12 trailing footer (ignored by parser)
    CHECK(msh.header.version == 12);
    CHECK(msh.header.numMesh == 7);
    CHECK(msh.header.numBones == 26);
    CHECK(msh.bones.size() == 26);
    CHECK(msh.meshes.size() == 7);
    if (msh.meshes.size() == 7) {
        const char* names[7] = {"Wa_Ropie_D01_glove_R", "Wa_Ropie_D01_boots", "Wa_Ropie_D01_body",
                                "Wa_Ropie_D01_leg", "Wa_Ropie_D01_glove_L", "Wa_Hair01_Yellow", "Wa_Head01"};
        const int verts[7] = {59, 140, 127, 103, 59, 271, 118};
        const int indices[7] = {137, 265, 263, 225, 137, 513, 348};
        const int tris[7] = {78, 160, 154, 144, 78, 278, 206};
        for (int i = 0; i < 7; ++i) {
            const Mesh& m = msh.meshes[static_cast<std::size_t>(i)];
            CHECK(m.meshName == names[i]);
            CHECK(m.numVertex == verts[i]);
            CHECK(m.numIndex == indices[i]);
            CHECK(m.renderModeRaw == 257);
            CHECK(m.renderMode == RenderMode::TriangleStripAnim);
            CHECK(static_cast<int>(build_faces(m).size() / 3) == tris[i]);
        }
    }
    print_msh_summary("warrior", msh);

    Skn skn;
    err = "sentinel";
    CHECK(skn_bytes.size() == 9130);
    CHECK(parse_skn(skn_bytes, skn, &err));
    CHECK(err.empty());
    CHECK(skn.consumed == skn_bytes.size());
    CHECK(skn.numEntries == 7);
    CHECK(skn.entries.size() == 7);
    {
        const std::vector<MeshMaterial> mats = resolve_materials(msh, skn);
        CHECK(mats.size() == 7);
        const char* want_entry[7] = {"Warrior_D01_glove", "Warrior_D01_boots", "Warrior_D01_body",
                                     "Warrior_D01_leg", "Warrior_D01_glove", "Wa_Basic_Hair", "Wa_Basic_Head"};
        const char* want_tex[7] = {"Wa_Ropie_D01_Glove.dds", "Wa_Ropie_D01_Boots.dds", "Wa_Ropie_D01_Body.dds",
                                   "Wa_Ropie_D01_Leg.dds", "Wa_Ropie_D01_Glove.dds", "Wa_hair01_Yellow.dds",
                                   "Wa_Head01.dds"};
        for (std::size_t i = 0; i < mats.size() && i < 7; ++i) {
            CHECK(mats[i].valid);
            CHECK(mats[i].entryName == want_entry[i]);
            CHECK(mats[i].diffuseTexName == want_tex[i]);
            CHECK(mats[i].fxName == "Diffuse.fx");
        }
        std::printf("  warrior SKN: entries=%zu materials=%zu tex[0]='%s' tex[6]='%s'\n", skn.entries.size(),
                    mats.size(), mats.empty() ? "" : mats[0].diffuseTexName.c_str(),
                    mats.size() > 6 ? mats[6].diffuseTexName.c_str() : "");
    }

    if (msh.meshes.size() != 7 || overline < 0) return;

    // Reference values from SkeletalAnimator.
    {
        EvalResult ev0 = evaluate(msh, ani, overline, 0.0f);
        const float b0[] = {-11.2837f, 12.2321f, -21.4160f, 28.5502f, 86.3584f, 31.9557f};
        check_eval_summary(ev0, 59.9067, 26.8517, b0);

        const std::vector<Mat4> skin0 = compute_skin_matrices(msh, &ani, overline, 0.0f);
        CHECK(skin0.size() == 26);
        const float s5[16] = {-0.48207f, -0.48029f, 0.73276f, 0, 0.55547f, 0.47923f, 0.67955f, 0,
                              -0.67754f, 0.73462f, 0.03577f, 0, 7.4705f, 15.0810f, -10.4229f, 1};
        const float s17[16] = {0.44951f, -0.06763f, -0.89071f, 0, 0.52389f, 0.82760f, 0.20156f, 0,
                               0.72352f, -0.55724f, 0.40744f, 0, -33.1224f, 12.8791f, 22.0901f, 1};
        check_skin(skin0, 5, s5);
        check_skin(skin0, 17, s17, 2e-3f);

        const float p_m0v0[] = {7.7091f, 66.0638f, 4.0823f};
        const float n_m0v0[] = {-0.80605f, 0.57870f, -0.12403f};
        const float p_m1v100[] = {20.6208f, 15.4209f, -21.4160f};
        const float n_m1v100[] = {0.53889f, -0.28899f, -0.79125f};
        const float p_m5v270[] = {-5.2111f, 78.2458f, 19.1664f};
        const float n_m5v270[] = {-0.94435f, -0.18375f, -0.27283f};
        const float p_m6v117[] = {12.0490f, 67.6936f, 21.1300f};
        const float n_m6v117[] = {0.90628f, -0.37008f, 0.20420f};
        check_vertex(ev0, 0, 0, p_m0v0, n_m0v0);
        check_vertex(ev0, 1, 100, p_m1v100, n_m1v100);
        check_vertex(ev0, 5, 270, p_m5v270, n_m5v270);
        check_vertex(ev0, 6, 117, p_m6v117, n_m6v117);

        EvalResult ev475 = evaluate(msh, ani, overline, 47.5f);
        const float b475[] = {-35.8340f, -2.5137f, -29.2476f, 42.2643f, 59.6166f, 43.8831f};
        check_eval_summary(ev475, 78.3627, 47.8324, b475);

        EvalResult ev95 = evaluate(msh, ani, overline, 95.0f);
        const float b95[] = {-16.6486f, -0.0155f, -20.8392f, 28.8069f, 88.3605f, 24.3959f};
        check_eval_summary(ev95, 68.8515, 26.1150, b95);

        std::printf("  warrior OverLine_Landing3: f0 max=%.4f avg=%.4f | f47.5 max=%.4f avg=%.4f | f95 max=%.4f avg=%.4f\n",
                    ev0.max_disp, ev0.avg_disp, ev475.max_disp, ev475.avg_disp, ev95.max_disp, ev95.avg_disp);
    }
}

bool test_fixtures()
{
    const char* env = std::getenv("DN_PAK_DIR");
    const std::string dir = (env && *env) ? env : "L:\\DragonNest";
    std::printf("\n== D-F. PAK fixtures from %s ==\n", dir.c_str());

    pak::PakFile r08, r11, r25, r26, r28, r31;
    try {
        r08 = open_pak(dir, 8);
        r11 = open_pak(dir, 11);
        r25 = open_pak(dir, 25);
        r26 = open_pak(dir, 26);
        r28 = open_pak(dir, 28);
        r31 = open_pak(dir, 31);
    } catch (const std::exception& ex) {
        std::printf("FAIL: cannot open PAK fixtures in %s: %s\n", dir.c_str(), ex.what());
        ++g_failures;
        return false;
    }

    try {
        test_wing(r25);
        test_archer(r08, r11, r31);
        test_warrior(r08, r28);

        std::printf("\n== G. Truncated real assets and zero-length PAK entry ==\n");
        const auto wing_msh = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.msh");
        const auto wing_skn = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.skn");
        const auto wing_ani = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.ani");
        const auto archer_ani = read_asset(r31, "resource\\char\\player\\archer\\archer_normal.ani");
        // Truncation of real files at a variety of boundaries must be rejected gracefully.
        const std::size_t cuts[] = {0, 1, 23, 24, 255, 256, 512, 1023, 1024, 1025, 4096};
        for (std::size_t cut : cuts) {
            if (cut < wing_msh.size()) {
                Msh out;
                std::string e;
                CHECK(!parse_msh(truncated(wing_msh, cut), out, &e) && !e.empty());
            }
            if (cut < wing_skn.size()) {
                Skn out;
                std::string e;
                CHECK(!parse_skn(truncated(wing_skn, cut), out, &e) && !e.empty());
            }
            if (cut < wing_ani.size()) {
                Ani out;
                std::string e;
                CHECK(!parse_ani(truncated(wing_ani, cut), out, &e) && !e.empty());
            }
        }
        {
            Msh out;
            std::string e;
            CHECK(!parse_msh(truncated(wing_msh, wing_msh.size() / 3), out, &e) && !e.empty());
            CHECK(out.meshes.empty() && out.consumed == 0);
            CHECK(!parse_msh(truncated(wing_msh, wing_msh.size() - 1), out, &e) && !e.empty());
            // The failure path must leave the output empty.
            CHECK(out.meshes.empty() && out.bones.empty() && out.consumed == 0);
            Skn sout;
            CHECK(!parse_skn(truncated(wing_skn, wing_skn.size() / 2), sout, &e) && !e.empty());
            CHECK(sout.entries.empty());
            Ani aout;
            CHECK(!parse_ani(truncated(wing_ani, wing_ani.size() / 2), aout, &e) && !e.empty());
            CHECK(aout.animations.empty());
            CHECK(!parse_ani(truncated(archer_ani, archer_ani.size() / 2), aout, &e) && !e.empty());
            CHECK(aout.animationData.empty());
        }

        // Zero-length PAK entry (tombstone) -> empty buffer -> parser rejects with a message.
        {
            const pak::Entry* tomb = r26.find("resource\\char\\player\\archer\\archer_normal.ani");
            CHECK(tomb != nullptr);
            if (tomb != nullptr) {
                CHECK(tomb->isTombstone());
                const auto bytes = r26.readSubfile(*tomb);
                CHECK(bytes.empty());
                Ani out;
                std::string e_ani;
                CHECK(!parse_ani(bytes, out, &e_ani) && !e_ani.empty());
                Msh mout;
                std::string e_msh;
                CHECK(!parse_msh(bytes, mout, &e_msh) && !e_msh.empty());
                Skn kout;
                std::string e_skn;
                CHECK(!parse_skn(bytes, kout, &e_skn) && !e_skn.empty());
                std::printf("  tombstone %s: %zu bytes -> ANI error: '%s'\n", tomb->fullPath.c_str(), bytes.size(), e_ani.c_str());
            }
        }
    } catch (const std::exception& ex) {
        std::printf("FAIL: fixture exception: %s\n", ex.what());
        ++g_failures;
        return false;
    }
    return true;
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("mesh_test: MSH / SKN / ANI parser + skinning tests\n");
    test_math();
    test_synthetic_parsers();

    // Load wing real files first for the negative tests too.
    std::vector<std::uint8_t> wing_msh, wing_skn, wing_ani;
    {
        const char* env = std::getenv("DN_PAK_DIR");
        const std::string dir = (env && *env) ? env : "L:\\DragonNest";
        try {
            pak::PakFile r25 = open_pak(dir, 25);
            wing_msh = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.msh");
            wing_skn = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.skn");
            wing_ani = read_asset(r25, "resource\\item\\cash_item\\cash_wing_solareclipse.ani");
        } catch (const std::exception& ex) {
            std::printf("FAIL: cannot read wing fixtures for negative tests: %s\n", ex.what());
            ++g_failures;
        }
    }
    if (!wing_msh.empty()) test_negative_inputs(wing_msh, wing_skn, wing_ani);
    test_fixtures();

    std::printf("\n======================================================\n");
    std::printf("mesh_test: %d checks, %d failures -> %s\n", g_checks, g_failures,
                g_failures == 0 ? "ALL PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
