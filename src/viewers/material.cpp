#include "viewers/material.hpp"

#include <string_view>

namespace dnt::viewers {
namespace {

std::string trim_ascii(std::string_view s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && static_cast<unsigned char>(s[b]) <= 0x20u) ++b;
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= 0x20u) --e;
    return std::string(s.substr(b, e - b));
}

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}

bool iequals_trimmed(std::string_view a, std::string_view b) {
    const std::string ta = lower_ascii(trim_ascii(a));
    const std::string tb = lower_ascii(trim_ascii(b));
    return ta == tb;
}

} // namespace

MeshMaterial mesh_material_from_entry(const SknEntry& e) {
    MeshMaterial m;
    m.valid = true;
    m.entryName = trim_ascii(e.entryName);
    m.fxName = trim_ascii(e.fxFileName);
    m.alpha = e.unknownA;
    // CEtSkinInstance::RenderSubMesh skips submeshes when fAlpha <= FLT_EPSILON.
    m.skipSubmesh = m.alpha <= 1e-5f;
    if (m.skipSubmesh) m.alpha = 1.0f;

    // bEnableAlphablend is a 1-byte bool at the start of unknownB.
    m.alphaBlend = e.unknownB[0] != 0;

    const std::string fx = lower_ascii(m.fxName);
    m.unlit = fx.find("flat") != std::string::npos || fx.find("skybox") != std::string::npos;
    m.emissive = fx.find("emissive") != std::string::npos;
    if (fx.find("ghost") != std::string::npos || fx.find("hologram") != std::string::npos)
        m.alphaBlend = true;

    for (const SknParameter& p : e.parameters) {
        const std::string key = lower_ascii(p.name);
        if (p.type == SknParamType::Vec4) {
            if (key.find("diffuse") != std::string::npos) {
                m.diffuse = p.vec4;
            } else if (key.find("ambient") != std::string::npos) {
                m.ambient = p.vec4;
                // CEtSkin sets m_nAlphaParamIndex only for g_MaterialAmbient.
                if (key.ends_with("g_materialambient")) m.hasAmbientParam = true;
            }
        } else if (p.type == SknParamType::String) {
            const std::string s = trim_ascii(p.stringVal);
            if (key.find("diffusetex") != std::string::npos ||
                key.find("diffuse_tex") != std::string::npos ||
                key.find("diffusemap") != std::string::npos) {
                if (!s.empty()) m.diffuseTexName = s;
            } else if (m.diffuseTexName.empty() &&
                       lower_ascii(s).ends_with(".dds") &&
                       key.find("tex") != std::string::npos) {
                m.diffuseTexName = s;
            }
        }
    }
    return m;
}

std::vector<MeshMaterial> resolve_materials(const Msh& msh, const Skn* skn) {
    const std::size_t mesh_count = msh.meshes.size();
    if (skn == nullptr) return {};
    const std::vector<SknEntry>& entries = skn->entries;
    std::vector<MeshMaterial> out(mesh_count);

    const bool strict_index = entries.size() == mesh_count;
    for (std::size_t i = 0; i < mesh_count; ++i) {
        const Mesh& mesh = msh.meshes[i];
        const SknEntry* match = nullptr;
        if (strict_index) {
            match = &entries[i];
        } else {
            const std::string mesh_name = trim_ascii(mesh.meshName);
            for (const SknEntry& e : entries) {
                if (iequals_trimmed(e.entryName, mesh_name)) {
                    match = &e;
                    break;
                }
            }
            if (match == nullptr && i < entries.size()) match = &entries[i];
        }
        if (match == nullptr) continue;
        out[i] = mesh_material_from_entry(*match);
    }
    return out;
}

} // namespace dnt::viewers
