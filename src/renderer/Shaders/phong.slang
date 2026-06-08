// phong.slang — Phong vertex/fragment shaders for mole.

#include "common.slangh"

[[vk::binding(0, 0)]]
ConstantBuffer<UniformData> ubo;

[[vk::binding(1, 0)]]
Texture2D<float4> texDiffuse;

[[vk::binding(2, 0)]]
SamplerState smp;

// ── Vertex ───────────────────────────────────────────────────────────────────

[shader("vertex")]
VertexOutput vertMain(VertexInput input)
{
    VertexOutput output;

    float4 worldPos   = mul(ubo.model, float4(input.position, 1.0));
    output.worldPos   = worldPos.xyz;
    output.position   = mul(ubo.projection, mul(ubo.view, worldPos));
    output.normal     = normalize(mul((float3x3)ubo.model, input.normal));
    output.uv         = input.uv;

    return output;
}

// ── Fragment ─────────────────────────────────────────────────────────────────

[shader("fragment")]
float4 fragMain(VertexOutput input) : SV_Target
{
    float3 N = normalize(input.normal);
    float3 L = normalize(-ubo.lightDir);
    float3 V = normalize(ubo.cameraPos - input.worldPos);

    // Ambient
    float ambient = 0.15;

    // Diffuse
    float diff = max(dot(N, L), 0.0);

    // Specular (Blinn-Phong)
    float3 H = normalize(L + V);
    float spec = pow(max(dot(N, H), 0.0), 32.0) * 0.5;

    // Sample diffuse texture.
    float3 texColor = texDiffuse.Sample(smp, input.uv).rgb;

    float3 color = texColor * (ambient + diff) + float3(1, 1, 1) * spec;

    return float4(color, 1.0);
}