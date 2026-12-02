static const float PI = 3.14159265358979323846;

struct CameraParameters {
    column_major float4x4 viewProjection;
    uint heightmapIndex;
    uint colorMapIndex;
    uint samplerIndex;

    float heightScale;
    float heightPow;
};

[[vk::push_constant]] ConstantBuffer<CameraParameters> camera;

struct VertexInput {
    float3 position;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
};

// Equirectangular maps: longitude wraps and north is at the top.
float2 mapUV(float3 direction) {
    return float2(0.5 - atan2(direction.z, direction.x) / (2.0 * PI),
        0.5 - asin(clamp(direction.y, -1.0, 1.0)) / PI);
}

[require(spvDescriptorHeapEXT)]
[shader("vertex")]
VertexOutput vertexMain(VertexInput vertexInput) {
    float3 direction = normalize(vertexInput.position);
    Texture2D heightmap = Texture2D.Handle(uint2(camera.heightmapIndex, 0));
    SamplerState mapSampler = SamplerState.Handle(uint2(camera.samplerIndex, 0));
    float elevation = heightmap.SampleLevel(mapSampler, mapUV(direction), 0.0).r;
    // Apply a power function to the elevation to exaggerate the height differences.
    float shapedHeight = pow(saturate(elevation), camera.heightPow);

    VertexOutput output;
    output.worldPosition = direction * (1.0 + shapedHeight * camera.heightScale);
    output.position = mul(camera.viewProjection, float4(output.worldPosition, 1.0));
    return output;
}

[require(spvDescriptorHeapEXT)]
[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target {    
    Texture2D colorMap = Texture2D.Handle(uint2(camera.colorMapIndex, 0));
    SamplerState mapSampler = SamplerState.Handle(uint2(camera.samplerIndex, 0));
    
    // Reconstruct UVs per fragment to avoid interpolation across the longitude seam.
    float3 color = colorMap.SampleLevel(mapSampler, mapUV(normalize(input.worldPosition)), 0.0).rgb;
    return float4(color, 1.0);
}
