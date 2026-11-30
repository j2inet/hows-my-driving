// HLSL source for every shader. Compiled at start-up with D3DCompile.
#pragma once

namespace ShaderSource
{
    // Shared constant buffers and lighting.
    inline const char* kCommon = R"HLSL(
#pragma pack_matrix(row_major)

cbuffer FrameConstants : register(b0)
{
    float4x4 ViewProj;
    float4 CameraPos;
    float4 Ambient;       // rgb premultiplied by intensity
    float4 LightPos;      // xyz = position, w = range
    float4 LightColor;    // rgb premultiplied by intensity
    float4 Grid;          // x = enabled, y = minor cell size, z = major cell size, w = minor fade
    float4 Misc;          // x = time
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 World;
    float4 BaseColor;
    float4 Flags;         // x: 0 = lit, 1 = terrain, 2 = unlit; y: textured; z: skinned
};

cbuffer SkinConstants : register(b2)
{
    float4x4 Joints[128];
};

Texture2D DiffuseTexture : register(t0);
SamplerState LinearSampler : register(s0);

struct PSInput
{
    float4 pos : SV_POSITION;
    float3 world : WORLDPOS;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
};

float3 Shade(float3 albedo, float3 worldPos, float3 n)
{
    float3 toLight = LightPos.xyz - worldPos;
    float dist = length(toLight);
    float3 l = toLight / max(dist, 1e-4);
    float atten = 1.0 / (1.0 + (dist / LightPos.w) * (dist / LightPos.w));
    // Two-sided diffuse so thin or open meshes are lit from either side.
    float ndl = abs(dot(n, l));
    float3 light = Ambient.rgb + LightColor.rgb * ndl * atten;
    return albedo * light;
}

float GridLines(float2 p, float cell)
{
    float2 coord = p / cell;
    float2 w = fwidth(coord);
    float2 g = abs(frac(coord - 0.5) - 0.5) / max(w, 1e-5);
    float lineV = 1.0 - saturate(min(g.x, g.y));
    // Fade lines out where cells get smaller than a few pixels (distance / grazing angles).
    float pixelsPerCell = 1.0 / max(max(w.x, w.y), 1e-5);
    return lineV * saturate((pixelsPerCell - 4.0) / 8.0);
}

float3 TerrainAlbedo(float3 worldPos)
{
    float h = worldPos.z;
    if (h < 0.0)
    {
        // Under water: grey, darker with depth.
        float d = saturate(-h / 20.0);
        return lerp(float3(0.52, 0.52, 0.5), float3(0.3, 0.3, 0.3), d);
    }
    // Grass: lighter on higher ground.
    float k = saturate((h - 2.0) / 30.0);
    return lerp(float3(0.30, 0.56, 0.24), float3(0.45, 0.62, 0.32), k);
}

float4 MainPS(PSInput input) : SV_TARGET
{
    // Gradient operations (texture sampling, fwidth) are evaluated outside of flow control.
    float4 tex = DiffuseTexture.Sample(LinearSampler, input.uv);
    float minor = GridLines(input.world.xy, Grid.y) * Grid.w;
    float major = GridLines(input.world.xy, Grid.z);

    float4 albedo = input.color * BaseColor;
    albedo *= lerp(float4(1, 1, 1, 1), tex, step(0.5, Flags.y));
    bool terrain = Flags.x > 0.5 && Flags.x < 1.5;
    if (terrain)
        albedo.rgb = TerrainAlbedo(input.world);
    if (Flags.x > 1.5)
        return albedo;
    float3 n = normalize(input.normal);
    float3 c = Shade(albedo.rgb, input.world, n);
    if (terrain && Grid.x > 0.5)
    {
        c = lerp(c, float3(0.95, 0.95, 0.95), minor * 0.35);
        c = lerp(c, float3(1.0, 1.0, 1.0), major * 0.55);
    }
    return float4(c, albedo.a);
}
)HLSL";

    // Static geometry: terrain, roads, water, lines.
    inline const char* kStaticVS = R"HLSL(
struct VSInput
{
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
};

PSInput MainVS(VSInput input)
{
    PSInput o;
    float4 w = mul(float4(input.pos, 1), World);
    o.pos = mul(w, ViewProj);
    o.world = w.xyz;
    o.normal = normalize(mul(input.normal, (float3x3)World));
    o.color = input.color;
    o.uv = float2(0, 0);
    return o;
}
)HLSL";

    // Terrain chunks: position + normal only.
    inline const char* kTerrainVS = R"HLSL(
struct VSInput
{
    float3 pos : POSITION;
    float3 normal : NORMAL;
};

PSInput MainVS(VSInput input)
{
    PSInput o;
    float4 w = mul(float4(input.pos, 1), World);
    o.pos = mul(w, ViewProj);
    o.world = w.xyz;
    o.normal = input.normal;
    o.color = float4(1, 1, 1, 1);
    o.uv = float2(0, 0);
    return o;
}
)HLSL";

    // glTF models with optional skinning.
    inline const char* kModelVS = R"HLSL(
struct VSInput
{
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    uint4 joints : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
};

PSInput MainVS(VSInput input)
{
    PSInput o;
    float4 p = float4(input.pos, 1);
    float3 n = input.normal;
    if (Flags.z > 0.5)
    {
        float4x4 skin = Joints[input.joints.x] * input.weights.x + Joints[input.joints.y] * input.weights.y +
                        Joints[input.joints.z] * input.weights.z + Joints[input.joints.w] * input.weights.w;
        p = mul(p, skin);
        n = mul(n, (float3x3)skin);
    }
    float4 w = mul(p, World);
    o.pos = mul(w, ViewProj);
    o.world = w.xyz;
    o.normal = normalize(mul(n, (float3x3)World));
    o.color = float4(1, 1, 1, 1);
    o.uv = input.uv;
    return o;
}
)HLSL";

    // Instanced spheres for terrain vertices.
    inline const char* kSphereVS = R"HLSL(
struct VSInput
{
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float4 instPos : INSTPOS;     // xyz = centre, w = radius
    float4 instColor : INSTCOLOR;
};

PSInput MainVS(VSInput input)
{
    PSInput o;
    float3 w = input.instPos.xyz + input.pos * input.instPos.w;
    o.pos = mul(float4(w, 1), ViewProj);
    o.world = w;
    o.normal = input.normal;
    o.color = input.instColor;
    o.uv = float2(0, 0);
    return o;
}
)HLSL";
}
