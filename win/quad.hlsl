// Ovel's GPU pipeline. Every instance is one quad; the pixel shader picks
// its fill by kind, so rects, gradients and glyphs of every layer share one
// draw. Colors leave the shader premultiplied, and the blend state is
// "one, one minus source alpha", so group layers composite like one rect.

cbuffer Frame : register(b0) {
    float2 target_size;  // pixels
    float group_alpha;   // 0..1: the composite pass's, or a draw's
    uint layer_count;    // layers with a view
};

// Per layer: (dx, dy, 0, 0), then its clip (x0, y0, x1, y1), in whole
// pixels, as the CPU rasterizer rounds them.
StructuredBuffer<int4> views : register(t2);

Texture2D<float> atlas : register(t0);
Texture2D<float4> layer : register(t1);

struct Inst {
    int4 rect : RECT;    // content x, y, w, h
    uint4 data : DATA;   // color, color_end, glyph, kind | layer << 8
};

struct QuadOut {
    float4 pos : SV_Position;
    nointerpolation int4 rect : RECT;   // screen x, y and w, h
    nointerpolation uint4 data : DATA;
    float4 clip : SV_ClipDistance0;     // left, top, right, bottom
};

static const uint CMD_GRADIENT = 2;
static const uint CMD_GLYPH = 3;
static const uint CMD_LAYER_SHIFT = 4;
static const uint CMD_GROUP_BEGIN = 5;
static const uint CMD_GROUP_END = 6;
static const uint CMD_ATLAS = 7;

QuadOut vs_quad(uint vid : SV_VertexID, Inst i) {
    uint kind = i.data.w & 255;
    uint l = i.data.w >> 8;
    int4 shift = int4(0, 0, 0, 0);
    float4 clip = float4(-1e9, -1e9, 1e9, 1e9);
    if (l < layer_count) {
        shift = views[l * 2];
        clip = float4(views[l * 2 + 1]);
    }
    int2 corner = int2(vid & 1, vid >> 1);
    int2 at = i.rect.xy - shift.xy;
    float2 p = float2(at + corner * i.rect.zw);
    QuadOut o;
    bool none = i.rect.z <= 0 || i.rect.w <= 0 || kind == CMD_LAYER_SHIFT || kind == CMD_GROUP_BEGIN || kind == CMD_GROUP_END;
    o.pos = none ? float4(-2, -2, 0, 1) : float4(p.x / target_size.x * 2 - 1, 1 - p.y / target_size.y * 2, 0, 1);
    o.rect = int4(at, i.rect.zw);
    o.data = i.data;
    o.clip = float4(p.x - clip.x, p.y - clip.y, clip.z - p.x, clip.w - p.y);
    return o;
}

uint4 bytes_of(uint c) {
    return uint4((c >> 24) & 255, (c >> 16) & 255, (c >> 8) & 255, c & 255);
}

float4 ps_quad(QuadOut i) : SV_Target {
    uint kind = i.data.w & 255;
    int2 local = int2(i.pos.xy) - i.rect.xy;
    float4 c = float4(bytes_of(i.data.x)) / 255.0;
    if (kind == CMD_GRADIENT) {
        // The same integer steps as the CPU rasterizer.
        uint span = i.rect.z > 1 ? uint(i.rect.z - 1) : 1;
        uint t = (uint(local.x) * 255) / span;
        uint4 a = bytes_of(i.data.x);
        uint4 b = bytes_of(i.data.y);
        uint3 rgb = (a.rgb * (255 - t) + b.rgb * t) / 255;
        c = float4(float3(rgb) / 255.0, 1);
    } else if (kind == CMD_GLYPH) {
        // A 5x7 bitmap glyph, each of its pixels a cell x cell square; its
        // 35 bits come in glyph (low 32) and color_end (high 3).
        uint cell = max(uint(i.rect.z) / 5, 1);
        uint col = uint(local.x) / cell;
        uint row = uint(local.y) / cell;
        uint shift = (6 - row) * 5 + (4 - col);
        uint bit = shift < 32 ? (i.data.z >> shift) & 1 : (i.data.y >> (shift - 32)) & 1;
        if (bit == 0) discard;
    } else if (kind == CMD_ATLAS) {
        int2 texel = int2(i.data.z >> 16, i.data.z & 65535) + local;
        float cov = atlas.Load(int3(texel, 0));
        uint a = (bytes_of(i.data.x).a * uint(cov * 255.0 + 0.5) + 127) / 255;
        if (a == 0) discard;
        c.a = float(a) / 255.0;
    }
    // A group past the GPU's layers draws its children at its alpha.
    return float4(c.rgb * c.a, c.a) * group_alpha;
}

// The composite pass: one triangle over the target, scissored to the damage
// rect; it lays a group's layer over its outer target at the group's alpha.
float4 vs_full(uint vid : SV_VertexID) : SV_Position {
    float2 uv = float2((vid << 1) & 2, vid & 2);
    return float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1);
}

float4 ps_composite(float4 pos : SV_Position) : SV_Target {
    return layer.Load(int3(int2(pos.xy), 0)) * group_alpha;
}
