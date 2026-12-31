// Ovel's GPU pipeline. Every instance is one quad; the pixel shader picks
// its fill by kind, so rects, gradients and glyphs of every layer share one
// draw. Colors leave the shader premultiplied, and the blend state is
// "one, one minus source alpha", so group layers composite like one rect.

cbuffer Frame : register(b0) {
    float2 target_size;  // pixels
    float group_alpha;   // 0..1: the composite pass's, or a draw's
    uint layer_count;    // layers with a view
    // The posed node that ps_turned lays down, as `Turned` in render.blood.
    // To the flat pixel, from its middle: a row each for x, y and what they
    // are divided by. In w the light's strength and its place, from the middle.
    float4 back[3];
    float4 source;       // the flat pixels: x0, y0, x1, y1
    float4 veil;         // rgb and how much of it, 0..1
    float4 middle;       // the middle's x, y; 1 / light radius squared; 1 for four samples
};

// Per layer: (dx, dy, 0, 0), then its clip (x0, y0, x1, y1), in whole
// pixels, as the CPU rasterizer rounds them.
StructuredBuffer<int4> views : register(t2);

Texture2D<float> atlas : register(t0);
Texture2D<float4> layer : register(t1);
// The image of an image instance; none bound reads as clear.
Texture2D<float4> image : register(t3);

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

static const uint CMD_RECT = 0;
static const uint CMD_GLASS = 1;
static const uint CMD_GRADIENT = 2;
static const uint CMD_GLYPH = 3;
static const uint CMD_LAYER_SHIFT = 4;
static const uint CMD_GROUP_BEGIN = 5;
static const uint CMD_GROUP_END = 6;
static const uint CMD_ATLAS = 7;
static const uint CMD_LINE = 8;
static const uint CMD_LETTER = 9;
static const uint CMD_IMAGE = 10;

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

// A soft edge's coverage d pixels in from the edge, 0..255.
uint soft_ramp(int d, int soft) {
    uint t = min(255u, uint(2 * d + 1) * 255u / uint(2 * soft));
    return t * t * (765 - 2 * t) / 65025;
}

// Coverage 0..255 of pixel p of a w x h rect of shape s (a radius in
// bits 16 to 23, or a soft edge's width in the low 8): the same whole-number
// steps as shape_cover in render.blood, so both draw the same pixels.
uint shape_cover(int2 p, int w, int h, uint s) {
    int soft = int(s & 255);
    int r = int((s >> 16) & 255);
    uint cov = 255;
    if (soft > 0) {
        cov = (soft_ramp(min(p.x, w - 1 - p.x), soft) * soft_ramp(min(p.y, h - 1 - p.y), soft) + 127) / 255;
    } else {
        int cx = p.x < r ? 2 * p.x + 1 - 2 * r : (p.x >= w - r ? 2 * p.x + 1 - 2 * (w - r) : 0);
        int cy = p.y < r ? 2 * p.y + 1 - 2 * r : (p.y >= h - r ? 2 * p.y + 1 - 2 * (h - r) : 0);
        if (cx != 0 && cy != 0) {
            uint d4 = uint(cx * cx + cy * cy) * 256;
            int m = 16;
            [loop] while (m > 0) {
                int edge = 32 * r + 17 - 2 * m;
                if (edge >= 0 && d4 <= uint(edge * edge)) break;
                m--;
            }
            cov = (uint(m) * 255 + 8) / 16;
        }
    }
    return cov;
}

// Coverage 0..255 of pixel p of a line whose ends and width are packed in a
// and b: line_ends in render.blood says how, and LineShape.cover does the same.
uint line_cover(int2 p, uint a, uint b) {
    float unit = (b >> 31) != 0 ? 0.5 : 0.0625;
    uint code = (a >> 28) | (((b >> 28) & 7) << 4);
    float2 from = float2(a & 16383, (a >> 14) & 16383) * unit - 1;
    float2 d = float2(b & 16383, (b >> 14) & 16383) * unit - 1 - from;
    float len = max(sqrt(dot(d, d)), 0.001);
    float2 q = float2(p) + 0.5 - from;
    float inside;
    if (code == 0 || code == 127) {
        inside = (code == 127 ? -1 : 1) * (q.y * d.x - q.x * d.y) / len;
    } else {
        float2 e = q - saturate(dot(q, d) / (len * len)) * d;
        inside = code / 16.0 - sqrt(dot(e, e));
    }
    return uint(saturate(inside + 0.5) * 255 + 0.5);
}

float letter_texel(int2 at, int2 size, int2 p) {
    if (any(p < 0) || any(p >= size)) return 0;
    return atlas.Load(int3(at + p, 0));
}

// Coverage 0..255 of pixel p of a letter whose mask, place and scale are
// packed in a and b: pack_letter in render.blood says how.
uint letter_cover(int2 p, uint a, uint b) {
    int2 at = int2(a & 2047, (a >> 11) & 2047);
    int2 size = int2(b & 255, (b >> 8) & 255);
    float2 uv = (float2(p) + 0.5 - float2((a >> 22) & 31, a >> 27) / 16.0) * ((b >> 16) / 4096.0) - 0.5;
    int2 q = int2(floor(uv));
    float2 k = uv - floor(uv);
    float up = lerp(letter_texel(at, size, q), letter_texel(at, size, q + int2(1, 0)), k.x);
    float low = lerp(letter_texel(at, size, q + int2(0, 1)), letter_texel(at, size, q + int2(1, 1)), k.x);
    return uint(lerp(up, low, k.y) * 255 + 0.5);
}

// Where pixel k of a side n pixels long falls on a side of the image size
// pixels long, in 1/256 of its pixels: the same whole-number steps as place
// in image.blood, so both draw the same pixels.
uint place(uint k, uint n, uint size) {
    if (n <= size + 1 && size <= n + 1) return min(k, size - 1) * 256;
    uint d = n * 2;
    // (k * 2 + 1) * size in two parts: whole it would not fit in 32 bits.
    uint a = k * 2 + 1;
    uint high = a * (size >> 7);
    uint rest = high % d * 128 + a * (size & 127);
    uint at = (high / d * 128 + rest / d) * 256 + rest % d * 256 / d;
    return min(max(at, 128) - 128, (size - 1) * 256);
}

// A texel as red, green, blue, alpha: the texture holds them the other way round.
uint4 image_texel(uint2 p) {
    return uint4(image.Load(int3(p, 0)).abgr * 255.0 + 0.5);
}

// The image's color at pixel p of a rect of w x h pixels, mixed from the
// four texels around it. A see-through one counts less, as on the CPU.
// cut is an image instance's color_end: the pixels a cover cuts off one
// side, half at each end, as place_cut and cuts in image.blood read it.
uint4 image_at(uint2 p, uint w, uint h, uint cut) {
    uint iw, ih;
    image.GetDimensions(iw, ih);
    if (iw == 0 || ih == 0) return uint4(0, 0, 0, 0);
    uint n = (cut & 0x7fffffff) >> 8;
    uint2 c = (cut >> 31) != 0 ? uint2(0, n) : uint2(n, 0);
    uint2 at = uint2(place(p.x + c.x / 2, w + c.x, iw), place(p.y + c.y / 2, h + c.y, ih));
    uint2 a = at >> 8;
    uint2 f = at & 255;
    if (f.x == 0 && f.y == 0) return image_texel(a);
    uint2 b = min(a + 1, uint2(iw - 1, ih - 1));
    uint4 c0 = image_texel(a), c1 = image_texel(uint2(b.x, a.y));
    uint4 c2 = image_texel(uint2(a.x, b.y)), c3 = image_texel(b);
    uint4 weight = uint4((256 - f.x) * (256 - f.y), f.x * (256 - f.y), (256 - f.x) * f.y, f.x * f.y);
    if ((c0.a & c1.a & c2.a & c3.a) == 255) return (c0 * weight.x + c1 * weight.y + c2 * weight.z + c3 * weight.w + 32768) >> 16;
    weight *= uint4(c0.a, c1.a, c2.a, c3.a);
    uint all = weight.x + weight.y + weight.z + weight.w;
    if (all == 0) return uint4(0, 0, 0, 0);
    uint3 rgb = (c0.rgb * weight.x + c1.rgb * weight.y + c2.rgb * weight.z + c3.rgb * weight.w + all / 2) / all;
    return uint4(rgb, (all + 32768) >> 16);
}

uint3 frost_texel(int2 p) {
    return uint3(layer.Load(int3(p, 0)).rgb * 255.0 + 0.5);
}

// What is behind pixel p of a pane of this size, blurred: mixed from the
// four kept points around it, as draw_pane in glass.blood does.
uint3 frost_at(int2 p, int2 size) {
    int2 last = (size + 3) / 4 - 1;
    int2 q = max(2 * p - 3, 0);
    int2 a = min(q >> 3, last);
    int2 b = min((q >> 3) + 1, last);
    uint2 f = uint2(q & 7);
    uint3 up = frost_texel(a) * (8 - f.y) + frost_texel(int2(a.x, b.y)) * f.y;
    uint3 next = frost_texel(int2(b.x, a.y)) * (8 - f.y) + frost_texel(b) * f.y;
    return (up * (8 - f.x) + next * f.x + 32) >> 6;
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
        uint cov = i.data.z != 0 ? shape_cover(local, i.rect.z, i.rect.w, i.data.z) : 255;
        if (cov == 0) discard;
        c = float4(float3(rgb) / 255.0, cov / 255.0);
    } else if (kind == CMD_GLYPH) {
        // A 5x7 bitmap glyph, each of its pixels a cell x cell square; its
        // 35 bits come in glyph (low 32) and color_end (high 3).
        uint cell = max(uint(i.rect.z) / 5, 1);
        uint col = uint(local.x) / cell;
        uint row = uint(local.y) / cell;
        uint shift = (6 - row) * 5 + (4 - col);
        uint bit = shift < 32 ? (i.data.z >> shift) & 1 : (i.data.y >> (shift - 32)) & 1;
        if (bit == 0) discard;
    } else if ((kind == CMD_RECT || kind == CMD_GLASS) && i.data.z != 0) {
        // Of a pane that blurs, the low bits say how much of it shows.
        uint shown = kind == CMD_GLASS ? i.data.z & 255 : 0;
        uint shape = shown != 0 ? i.data.z & 0xffffff00 : i.data.z;
        uint a = bytes_of(i.data.x).a;
        // The light on its top, as sheen_row in render.blood.
        uint3 rgb = bytes_of(i.data.x).rgb;
        uint k = ((i.data.z >> 8) & 255) * uint(max(i.rect.w - 1 - local.y, 0)) / uint(max(i.rect.w - 1, 1));
        rgb += (255 - rgb) * k / 255;
        // Its edge, as inner_cover and edge_color there.
        int e = int(i.data.z >> 24);
        if (e > 0) {
            int2 q = local - e;
            int2 size = i.rect.zw - 2 * e;
            uint inner = 0;
            if (all(q >= 0) && all(q < size)) inner = shape_cover(q, size.x, size.y, uint(max(int((i.data.z >> 16) & 255) - e, 0)) << 16);
            uint4 over = bytes_of(i.data.y);
            uint m = (over.a * (255 - inner) + 127) / 255;
            if (m > 0) {
                uint of_fill = a * (255 - m);
                uint of_edge = 255 * m;
                uint sum = of_fill + of_edge;
                rgb = (rgb * of_fill + over.rgb * of_edge + sum / 2) / sum;
                a = (sum + 127) / 255;
            }
        }
        if (shown != 0) {
            rgb = (frost_at(local, i.rect.zw) * (255 - a) + rgb * a + 127) / 255;
            a = shown;
        }
        a = (a * shape_cover(local, i.rect.z, i.rect.w, shape) + 127) / 255;
        if (a == 0) discard;
        c = float4(float3(rgb), float(a)) / 255.0;
    } else if (kind == CMD_ATLAS) {
        int2 texel = int2(i.data.z >> 16, i.data.z & 65535) + local;
        float cov = atlas.Load(int3(texel, 0));
        uint a = (bytes_of(i.data.x).a * uint(cov * 255.0 + 0.5) + 127) / 255;
        if (a == 0) discard;
        c.a = float(a) / 255.0;
    } else if (kind == CMD_LINE) {
        uint a = (bytes_of(i.data.x).a * line_cover(local, i.data.z, i.data.y) + 127) / 255;
        if (a == 0) discard;
        c.a = float(a) / 255.0;
    }
    if (kind == CMD_LETTER) {
        uint a = (bytes_of(i.data.x).a * letter_cover(local, i.data.z, i.data.y) + 127) / 255;
        if (a == 0) discard;
        c.a = float(a) / 255.0;
    } else if (kind == CMD_IMAGE) {
        uint4 v = image_at(uint2(local), uint(i.rect.z), uint(i.rect.w), i.data.y);
        uint a = (v.a * bytes_of(i.data.x).a + 127) / 255;
        // The low byte of color_end rounds the picture's corners.
        uint r = i.data.y & 255;
        if (r != 0) a = (a * shape_cover(local, i.rect.z, i.rect.w, r << 16) + 127) / 255;
        if (a == 0) discard;
        c = float4(float3(v.rgb), float(a)) / 255.0;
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

// The three passes of a pane's blur, as blur_behind in glass.blood. First a
// point for each 4 x 4 pixels of the frame, whose copy is bound as layer: the
// pane's corner is in middle, and the part of it that shows in source.
float4 ps_shrink(float4 pos : SV_Position) : SV_Target {
    int2 at = int2(middle.xy) + int2(pos.xy) * 4;
    int2 lo = int2(source.xy), hi = int2(source.zw) - 1;
    uint3 sum = 0;
    [loop] for (int k = 0; k < 16; k++) sum += frost_texel(clamp(at + int2(k & 3, k >> 2), lo, hi));
    return float4(float3((sum + 8) >> 4) / 255.0, 1);
}

// Then each point the sum of those up to middle.z away along one axis, which
// count less the farther they are; source.zw is how many points there are.
uint3 frost_sum(int2 p, int2 axis) {
    int r = int(middle.z);
    int2 last = int2(source.zw) - 1;
    uint3 sum = 0;
    [loop] for (int d = -r; d <= r; d++) sum += frost_texel(clamp(p + axis * d, 0, last)) * uint(r + 1 - abs(d));
    uint all = uint((r + 1) * (r + 1));
    return (sum + all / 2) / all;
}

float4 ps_across(float4 pos : SV_Position) : SV_Target {
    return float4(float3(frost_sum(int2(pos.xy), int2(1, 0))) / 255.0, 1);
}

// The last pass makes the colors stronger too.
float4 ps_down(float4 pos : SV_Position) : SV_Target {
    int3 c = int3(frost_sum(int2(pos.xy), int2(0, 1)));
    int l = (c.r * 54 + c.g * 183 + c.b * 19) >> 8;
    c = clamp((c * 384 + 128 - l * 128) >> 8, 0, 255);
    return float4(float3(c) / 255.0, 1);
}

float4 texel(int2 p) {
    if (p.x < source.x || p.y < source.y || p.x >= source.z || p.y >= source.w) return float4(0, 0, 0, 0);
    return layer.Load(int3(p, 0));
}

// The flat pixel, from the middle, that is seen at p; z is above 0 in front of the eye.
float3 flat_at(float2 p) {
    float3 q = float3(p, 1);
    return float3(dot(back[0].xyz, q), dot(back[1].xyz, q), dot(back[2].xyz, q));
}

float4 sample_at(float2 p) {
    float3 f = flat_at(p);
    if (f.z <= 0) return float4(0, 0, 0, 0);
    float2 s = clamp(f.xy / f.z, -1e6, 1e6) + middle.xy - 0.5;
    float2 at = floor(s);
    float2 k = s - at;
    int2 t = int2(at);
    return lerp(lerp(texel(t), texel(t + int2(1, 0)), k.x), lerp(texel(t + int2(0, 1)), texel(t + int2(1, 1)), k.x), k.y);
}

// The composite pass of a posed node, scissored to where it is seen: its
// layer as the eye sees it, with its light and its veil. The same steps as
// composite_turned in render.blood.
float4 ps_turned(float4 pos : SV_Position) : SV_Target {
    float2 p = pos.xy - middle.xy;
    float4 c;
    if (middle.w > 0) {
        c = 0.25 * (sample_at(p + float2(-0.125, -0.375)) + sample_at(p + float2(0.375, -0.125))
            + sample_at(p + float2(0.125, 0.375)) + sample_at(p + float2(-0.375, 0.125)));
    } else {
        c = sample_at(p);
    }
    if (back[0].w > 0) {
        float3 f = flat_at(p);
        float2 d = f.xy / f.z - float2(back[1].w, back[2].w);
        float near = max(1 - dot(d, d) * middle.z, 0);
        c.rgb += (c.a - c.rgb) * (back[0].w * near * near * c.a * c.a);
    }
    c.rgb += (veil.rgb * c.a - c.rgb) * veil.a;
    return c * group_alpha;
}
