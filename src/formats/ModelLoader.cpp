#include "formats/ModelLoader.h"

#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/material.h>

#include <algorithm>
#include <cstdio>

// ─── BoundingBox ─────────────────────────────────────────────────────────────

void BoundingBox::Expand(const float pos[3])
{
    for (int i = 0; i < 3; ++i)
    {
        min[i] = std::min(min[i], pos[i]);
        max[i] = std::max(max[i], pos[i]);
    }
}

void BoundingBox::GetCenter(float out[3]) const
{
    for (int i = 0; i < 3; ++i)
    {
        out[i] = (min[i] + max[i]) * 0.5f;
    }
}

float BoundingBox::GetRadius() const
{
    float dx = max[0] - min[0];
    float dy = max[1] - min[1];
    float dz = max[2] - min[2];

    return std::sqrt(dx * dx + dy * dy + dz * dz) * 0.5f;
}

// ─── ModelLoader ─────────────────────────────────────────────────────────────

static Mesh ProcessMesh(aiMesh* mesh, const aiScene* scene,
                       const std::filesystem::path& modelDir,
                       Model& model)
{
    Mesh result;
    result.vertices.reserve(mesh->mNumVertices);
    result.indices.reserve(mesh->mNumFaces * 3);

    for (unsigned int i = 0; i < mesh->mNumVertices; ++i)
    {
        Vertex v{};

        v.position[0] = mesh->mVertices[i].x;
        v.position[1] = mesh->mVertices[i].y;
        v.position[2] = mesh->mVertices[i].z;

        if (mesh->HasNormals())
        {
            v.normal[0] = mesh->mNormals[i].x;
            v.normal[1] = mesh->mNormals[i].y;
            v.normal[2] = mesh->mNormals[i].z;
        }

        if (mesh->HasTextureCoords(0))
        {
            v.uv[0] = mesh->mTextureCoords[0][i].x;
            v.uv[1] = mesh->mTextureCoords[0][i].y;
        }

        result.vertices.push_back(v);
    }

    for (unsigned int i = 0; i < mesh->mNumFaces; ++i)
    {
        const aiFace& face = mesh->mFaces[i];
        for (unsigned int j = 0; j < face.mNumIndices; ++j)
        {
            result.indices.push_back(face.mIndices[j]);
        }
    }

    // Extract diffuse texture.
    if (mesh->mMaterialIndex < scene->mNumMaterials)
    {
        aiMaterial* mat = scene->mMaterials[mesh->mMaterialIndex];
        aiString texPath;

        if (mat->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS)
        {
            std::string pathStr(texPath.C_Str());

            // Embedded texture: path starts with '*' followed by index.
            if (!pathStr.empty() && pathStr[0] == '*')
            {
                int texIdx = std::atoi(pathStr.c_str() + 1);
                if (texIdx >= 0 &&
                    static_cast<unsigned int>(texIdx) < scene->mNumTextures)
                {
                    // Store the embedded texture and record its index.
                    aiTexture* aiTex = scene->mTextures[texIdx];

                    if (aiTex->mHeight == 0)
                    {
                        // Compressed data (PNG/JPG) — copy before importer is destroyed.
                        EmbeddedTexture emb;
                        emb.data.assign(
                            reinterpret_cast<const unsigned char*>(aiTex->pcData),
                            reinterpret_cast<const unsigned char*>(aiTex->pcData) + aiTex->mWidth);
                        emb.formatHint = aiTex->achFormatHint;
                        result.embeddedTexIndex = static_cast<int>(model.embeddedTextures.size());
                        model.embeddedTextures.push_back(std::move(emb));
                    }
                }
            }
            else
            {
                // External file path.
                std::filesystem::path rel(pathStr);
                std::filesystem::path abs = modelDir / rel;

                if (std::filesystem::exists(abs))
                {
                    result.diffuseTexPath = abs.string();
                }
                else
                {
                    abs = modelDir / rel.filename();
                    if (std::filesystem::exists(abs))
                    {
                        result.diffuseTexPath = abs.string();
                    }
                }
            }
        }
    }

    return result;
}

static void ProcessNode(aiNode* node, const aiScene* scene,
                        Model& model, const std::filesystem::path& modelDir)
{
    for (unsigned int i = 0; i < node->mNumMeshes; ++i)
    {
        aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];
        Mesh    m    = ProcessMesh(mesh, scene, modelDir, model);

        // Update bounding box.
        for (auto& v : m.vertices)
        {
            model.bounds.Expand(v.position);
        }

        model.meshes.push_back(std::move(m));
    }

    for (unsigned int i = 0; i < node->mNumChildren; ++i)
    {
        ProcessNode(node->mChildren[i], scene, model, modelDir);
    }
}

Model ModelLoader::Load(const std::filesystem::path& path)
{
    Assimp::Importer importer;

    const aiScene* scene = importer.ReadFile(
        path.string(),
        aiProcess_Triangulate |
        aiProcess_GenNormals  |
        aiProcess_FlipUVs     |
        aiProcess_CalcTangentSpace);

    if (scene == nullptr || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0)
    {
        std::fprintf(stderr, "assimp: %s\n", importer.GetErrorString());
        return {};
    }

    Model model;
    ProcessNode(scene->mRootNode, scene, model, path.parent_path());

    return model;
}