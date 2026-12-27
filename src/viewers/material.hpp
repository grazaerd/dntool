#ifndef DNT_VIEWERS_MATERIAL_HPP
#define DNT_VIEWERS_MATERIAL_HPP

// Per-mesh render material derived from a .skn entry.
//
// C++20 material model (MeshMaterial, SknMaterials).
// Texture loading (DDS resolution across PAKs) is left to the caller;
// this module only holds the parsed material description and the MSH <-> SKN pairing.

#include <array>
#include <string>
#include <vector>

#include "viewers/msh.hpp"
#include "viewers/skn.hpp"

namespace dnt::viewers {

struct MeshMaterial {
    bool valid = false;       // false when no SKN entry matched this mesh
    std::string entryName;    // trimmed SKN entry name
    std::string fxName;       // trimmed SKN fx shader filename (e.g. "Diffuse.fx")
    std::string diffuseTexName; // g_DiffuseTex (or first .dds "tex" param); empty if none
    std::array<float, 4> diffuse{1.0f, 1.0f, 1.0f, 1.0f};   // g_MaterialDiffuse
    std::array<float, 4> ambient{0.7f, 0.7f, 0.7f, 1.0f};   // g_MaterialAmbient
    float alpha = 1.0f;       // SKN entry unknownA; forced to 1.0 when skipSubmesh
    bool hasAmbientParam = false; // had g_MaterialAmbient (alpha replaced by fAlphaValue in client)
    bool skipSubmesh = false; // fAlpha <= 1e-5 -> client skips this submesh
    bool alphaBlend = false;  // SKN entry unknownB[0] != 0, or Ghost/Hologram shader
    bool unlit = false;       // fx name contains "flat" or "skybox"
    bool emissive = false;    // fx name contains "emissive"
};

// MeshMaterial.fromEntry equivalent.
MeshMaterial mesh_material_from_entry(const SknEntry& entry);

// SknMaterials.resolve equivalent (without texture decoding):
// returns one material per MSH mesh, indexed like Msh::meshes. When SKN entry count equals
// mesh count, entry i is paired strictly with mesh i; otherwise entries are matched by
// trimmed case-insensitive entryName == meshName, falling back to index i. Unmatched meshes
// have valid == false. Returns an empty vector when skn is null.
std::vector<MeshMaterial> resolve_materials(const Msh& msh, const Skn* skn);
inline std::vector<MeshMaterial> resolve_materials(const Msh& msh, const Skn& skn) {
    return resolve_materials(msh, &skn);
}

} // namespace dnt::viewers

#endif // DNT_VIEWERS_MATERIAL_HPP
