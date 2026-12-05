#include "volume_sampling.hlsli"
struct Step {
    uint3 dimensions;
    float dt_over_spacing;
};
ConstantBuffer<Step> step : register(b0);
Texture3D<float> density : register(t0);
Texture3D<float4> velocity : register(t1);
RWTexture3D<float> density_destination : register(u0);
RWTexture3D<float4> velocity_destination : register(u1);

Texture3D<float> temperature : register(t2);
RWTexture3D<float> temperature_destination : register(u2);

[numthreads(4, 4, 4)]
void main(uint3 i : SV_DispatchThreadID) {
    if (any(i >= step.dimensions)) return;
    precise float3 departure = float3(i) - step.dt_over_spacing * velocity.Load(int4(i, 0)).xyz;
    // All fields use the old velocity and the same departure point.
    density_destination[i] = periodic_trilinear(density, departure, step.dimensions);
    velocity_destination[i] = float4(periodic_trilinear(velocity, departure, step.dimensions).xyz, 0.0);
    temperature_destination[i] = periodic_trilinear(temperature, departure, step.dimensions);
}
