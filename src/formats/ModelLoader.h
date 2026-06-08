#pragma once

#include <filesystem>
#include <vector>
#include <cstdint>

// Vertex format for Phong shading.
struct Vertex
{
    float position[3];
    float normal[3];
    float uv[2];
};

// Embedded texture data (from GLB or similar formats).
struct EmbeddedTexture
{
    std::vector<unsigned char> data;     // Compressed image data (PNG/JPG), owned copy.
    std::string                formatHint; // "png", "jpg", etc.
};

// A single mesh with vertex and index data.
struct Mesh
{
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
    std::string           diffuseTexPath;   // External file path, empty if none.
    int                   embeddedTexIndex = -1;  // Index into Model::embeddedTextures, -1 if none.
};

// Bounding box of a model.
struct BoundingBox
{
    float min[3] = {  1e30f,  1e30f,  1e30f };
    float max[3] = { -1e30f, -1e30f, -1e30f };

    void Expand(const float pos[3]);
    void GetCenter(float out[3]) const;
    float GetRadius() const;
};

// A loaded 3D model (one or more meshes).
struct Model
{
    std::vector<Mesh>             meshes;
    std::vector<EmbeddedTexture>  embeddedTextures;
    BoundingBox                   bounds;
};

// Loads 3D models via assimp.
class ModelLoader
{
public:
    // Load a model from disk. Returns empty model on failure.
    static Model Load(const std::filesystem::path& path);
};