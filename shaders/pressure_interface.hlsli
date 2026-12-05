struct Parameters {
    uint3 dimensions;
    float inverse_dt;
    float spacing_squared;
    float omega;
    uint groups;
    uint mode;
};
ConstantBuffer<Parameters> parameters : register(b0);
Texture3D<float> divergence : register(t0);
Texture3D<float> previous : register(t1);
RWTexture3D<float> next : register(u0);
RWStructuredBuffer<float4> partials : register(u1);
// [0]: mean divergence, RMS RHS, mean pressure, RMS residual; [1].x: invalid count.
RWStructuredBuffer<float4> statistics : register(u2);
float neighbor_sum(uint3 p) {
    uint3 lo = (p + parameters.dimensions - 1) % parameters.dimensions;
    uint3 hi = (p + 1) % parameters.dimensions;
    return previous.Load(int4(lo.x, p.y, p.z, 0)) + previous.Load(int4(hi.x, p.y, p.z, 0))
         + previous.Load(int4(p.x, lo.y, p.z, 0)) + previous.Load(int4(p.x, hi.y, p.z, 0))
         + previous.Load(int4(p.x, p.y, lo.z, 0)) + previous.Load(int4(p.x, p.y, hi.z, 0));
}
