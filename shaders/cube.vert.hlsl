#include "cube_interface.hlsli"

VolumeVaryings main(uint vertex : SV_VertexID) {
    VolumeVaryings output;
    output.screen = float2((vertex << 1) & 2, vertex & 2) * 2.0 - 1.0;
    // D3D12's viewport maps positive clip-space Y upward. Preserve the
    // original top-to-bottom screen varying used by the ray marcher.
    output.position = float4(output.screen.x, -output.screen.y, 0.0, 1.0);
    return output;
}
