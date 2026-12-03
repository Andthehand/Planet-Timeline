static const float PI = 3.14159265358979323846;

struct CameraParameters {
    column_major float4x4 viewProjection;
    uint heightmapIndex;
    uint colorMapIndex;
    uint samplerIndex;

    float heightScale;
    float heightPow;
    uint borderMapIndex;
    uint regionMapIndex;
    uint regionSamplerIndex;
    uint selectedCountry;
    uint selectedSubdivision;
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

struct FragmentOutput {
    float4 color : SV_Target0;
    float4 regionIds : SV_Target1;
};

float2 selectedRegions(float4 regionIds) {
    // Each ID occupies two little-endian bytes. Point sampling preserves the exact IDs.
    uint4 bytes = uint4(round(regionIds * 255.0));
    uint country = bytes.r | (bytes.g << 8);
    uint subdivision = bytes.b | (bytes.a << 8);
    bool countryMatch = country == camera.selectedCountry;
    bool subdivisionMatch = countryMatch && camera.selectedSubdivision != 0 &&
        subdivision == camera.selectedSubdivision;

    return float2(countryMatch ? 1.0 : 0.0, subdivisionMatch ? 1.0 : 0.0);
}

float2 selectionCoverage(Texture2D regionMap, SamplerState regionSampler, float2 uv,
    float2 dx, float2 dy) {
    uint width, height;
    regionMap.GetDimensions(width, height);
    float2 size = float2(width, height);
    if (max(length(dx * size), length(dy * size)) >= 1.0) {
        float2 a = (dx + dy) * 0.45;
        float2 b = (dx - dy) * 0.45;
        return (selectedRegions(regionMap.SampleLevel(regionSampler, uv + a, 0.0)) +
            selectedRegions(regionMap.SampleLevel(regionSampler, uv - a, 0.0)) +
            selectedRegions(regionMap.SampleLevel(regionSampler, uv + b, 0.0)) +
            selectedRegions(regionMap.SampleLevel(regionSampler, uv - b, 0.0))) * 0.25;
    }

    // When the map is magnified, interpolate membership in the selection, never the IDs.
    float2 texel = uv * size - 0.5;
    float2 fraction = frac(texel);
    float2 base = floor(texel) + 0.5;
    float2 top = lerp(selectedRegions(regionMap.SampleLevel(regionSampler, base / size, 0.0)),
        selectedRegions(regionMap.SampleLevel(regionSampler, (base + float2(1, 0)) / size, 0.0)), fraction.x);
    float2 bottom = lerp(selectedRegions(regionMap.SampleLevel(regionSampler, (base + float2(0, 1)) / size, 0.0)),
        selectedRegions(regionMap.SampleLevel(regionSampler, (base + 1.0) / size, 0.0)), fraction.x);
    return lerp(top, bottom, fraction.y);
}

float2 borderCoverage(Texture2D borderMap, SamplerState mapSampler, float2 uv, float2 dx, float2 dy) {
    uint width, height;
    borderMap.GetDimensions(width, height);
    float2 size = float2(width, height);
    float footprint = max(length(dx * size), length(dy * size));
    float texelsPerPixel = clamp(footprint, 0.75, 16.0);
    float2 radius = max(float2(0.9, 0.75), texelsPerPixel * float2(0.8, 0.6));
    float feather = texelsPerPixel * 0.5;
    // Distances are encoded from zero to 24 texels by tools/build_border_map.py.
    float2 inner = (radius - feather) / 24.0;
    float2 outer = (radius + feather) / 24.0;
    float2 distance = borderMap.SampleLevel(mapSampler, uv, 0.0).rg;
    float2 coverage = 1.0 - smoothstep(inner, outer, distance);
    if (footprint > 16.0) {
        // Sample more of the pixel where it covers a large stretch of the globe.
        float2 a = (dx + dy) * 0.25;
        float2 b = (dx - dy) * 0.25;
        float2 surrounding = 1.0 - 0.25 * (
            smoothstep(inner, outer, borderMap.SampleLevel(mapSampler, uv + a, 0.0).rg) +
            smoothstep(inner, outer, borderMap.SampleLevel(mapSampler, uv - a, 0.0).rg) +
            smoothstep(inner, outer, borderMap.SampleLevel(mapSampler, uv + b, 0.0).rg) +
            smoothstep(inner, outer, borderMap.SampleLevel(mapSampler, uv - b, 0.0).rg));
        coverage = lerp(coverage, surrounding, smoothstep(16.0, 32.0, footprint));
    }

    return coverage;
}

[require(spvDescriptorHeapEXT)]
[shader("fragment")]
FragmentOutput fragmentMain(VertexOutput input) {
    Texture2D colorMap = Texture2D.Handle(uint2(camera.colorMapIndex, 0));
    Texture2D borderMap = Texture2D.Handle(uint2(camera.borderMapIndex, 0));
    Texture2D regionMap = Texture2D.Handle(uint2(camera.regionMapIndex, 0));
    SamplerState mapSampler = SamplerState.Handle(uint2(camera.samplerIndex, 0));
    SamplerState regionSampler = SamplerState.Handle(uint2(camera.regionSamplerIndex, 0));

    // Reconstruct UVs per fragment to avoid interpolation across the longitude seam.
    float2 uv = mapUV(normalize(input.worldPosition));
    float3 color = colorMap.SampleLevel(mapSampler, uv, 0.0).rgb;

    // Longitude wraps, so measure across the seam using the shorter distance.
    float2 dx = ddx(uv);
    float2 dy = ddy(uv);
    dx.x -= round(dx.x);
    dy.x -= round(dy.x);
    float2 coverage = borderCoverage(borderMap, mapSampler, uv, dx, dy);
    float4 regionIds = regionMap.SampleLevel(regionSampler, uv, 0.0);
    color = lerp(color, float3(0.025, 0.07, 0.14), coverage.y * 0.9);
    color = lerp(color, float3(0.8, 0.87, 0.97), coverage.x * 0.85);
    if (camera.selectedCountry != 0) {
        float2 selected = selectionCoverage(regionMap, regionSampler, uv, dx, dy);
        // Boundary pixels blend both sides of the selection, including at the coast.
        float2 edge = 4.0 * selected * (1.0 - selected);
        color = lerp(color, float3(0.06, 0.36, 0.70), selected.x * 0.32);
        color = lerp(color, float3(0.18, 0.62, 1.0), edge.x * 0.9);
        color = lerp(color, float3(1.0, 0.55, 0.10), max(selected.y * 0.55, edge.y * 0.95));
    }
    return {float4(color, 1.0), regionIds};
}
