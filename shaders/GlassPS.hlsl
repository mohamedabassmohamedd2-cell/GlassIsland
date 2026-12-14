// Liquid glass: a rounded-rectangle lens over the captured desktop.
//  - edges refract (pull in content from just outside, like a thick glass rim)
//  - the middle magnifies slightly (convex lens) and is frosted (mip-map blur)
//  - colour fringes at the rim (chromatic aberration)
//  - adaptive darkening keeps white text readable on bright backgrounds
//  - Fresnel rim light + soft drop shadow
// All distances are in physical pixels. Output is premultiplied alpha.

cbuffer Params : register(b0)
{
    float2 center;      // pill centre
    float2 halfSize;    // pill half extents
    float  radius;      // corner radius
    float  scale;       // DPI scale (1.0 = 96 dpi)
    float  refraction;  // 0 = flat glass, 1 = default, 2 = strong
    float  blurLod;     // mip level used for frosting
    float  darkness;    // 0..1 tint towards black
    float  hasBackdrop; // 0 = no capture: dark fallback glass; 1 = captured desktop; 2 = native compositor blur behind
    float  opacity;     // fallback glass opacity
    float  maxLod;      // smallest mip (whole-region average)
    float2 canvas;      // canvas size
    float  fadeOut;     // 0 = solid, 1 = invisible (open/close animations)
    float  light;       // 1 = light appearance: frosted white glass (+2 = no drop shadow)
};

Texture2D    backdrop : register(t0);
SamplerState samp     : register(s0);

float sdRoundBox(float2 p, float2 b, float r)
{
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// Closed-form SDF gradient with 1-px smooth corner miter inside sharp boxes (saves 4 sdRoundBox calls/px).
float2 sdRoundBoxGrad(float2 p, float2 b, float r)
{
    float2 s = float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    float2 q = abs(p) - b + r;
    float2 g;
    if (max(q.x, q.y) > 0.0)
    {
        g = normalize(max(q, 0.0) + 1e-5);
    }
    else
    {
        float w = smoothstep(-1.0, 1.0, q.x - q.y);
        g = normalize(float2(w, 1.0 - w));
    }
    return s * g;
}

float3 frosted(float2 px, float lod)
{
    float2 uv = px / canvas;
    float2 o  = (scale * 2.5 * exp2(lod * 0.5)) / canvas;
    float3 c  = backdrop.SampleLevel(samp, uv, lod).rgb * 0.40;
    c += backdrop.SampleLevel(samp, uv + float2( o.x,  o.y), lod).rgb * 0.15;
    c += backdrop.SampleLevel(samp, uv + float2(-o.x,  o.y), lod).rgb * 0.15;
    c += backdrop.SampleLevel(samp, uv + float2( o.x, -o.y), lod).rgb * 0.15;
    c += backdrop.SampleLevel(samp, uv + float2(-o.x, -o.y), lod).rgb * 0.15;
    return c;
}

float frostedR(float2 px, float lod)
{
    float2 uv = px / canvas;
    float2 o  = (scale * 2.5 * exp2(lod * 0.5)) / canvas;
    float r   = backdrop.SampleLevel(samp, uv, lod).r * 0.40;
    r += backdrop.SampleLevel(samp, uv + float2( o.x,  o.y), lod).r * 0.15;
    r += backdrop.SampleLevel(samp, uv + float2(-o.x,  o.y), lod).r * 0.15;
    r += backdrop.SampleLevel(samp, uv + float2( o.x, -o.y), lod).r * 0.15;
    r += backdrop.SampleLevel(samp, uv + float2(-o.x, -o.y), lod).r * 0.15;
    return r;
}

float frostedB(float2 px, float lod)
{
    float2 uv = px / canvas;
    float2 o  = (scale * 2.5 * exp2(lod * 0.5)) / canvas;
    float b   = backdrop.SampleLevel(samp, uv, lod).b * 0.40;
    b += backdrop.SampleLevel(samp, uv + float2( o.x,  o.y), lod).b * 0.15;
    b += backdrop.SampleLevel(samp, uv + float2(-o.x,  o.y), lod).b * 0.15;
    b += backdrop.SampleLevel(samp, uv + float2( o.x, -o.y), lod).b * 0.15;
    b += backdrop.SampleLevel(samp, uv + float2(-o.x, -o.y), lod).b * 0.15;
    return b;
}

float4 main(float4 pos : SV_Position) : SV_Target
{
    const bool isLight  = fmod(light, 2.0) > 0.5;  // light: 0/1, +2 = no drop shadow
    const bool noShadow = light > 1.5;
    float2 p = pos.xy - center;
    float  d = sdRoundBox(p, halfSize, radius);

    // soft drop shadow, slightly below the pill
    float shadow = 0.0;
    if (!noShadow)
    {
        float ds = sdRoundBox(p - float2(0.0, 4.0 * scale), halfSize, radius);
        shadow = (isLight ? 0.14 : 0.24) * exp(-max(ds, 0.0) / (4.0 * scale));
    }

    float cover = saturate(0.5 - d);  // anti-aliased edge
    if (cover <= 0.0)
        return float4(0.0, 0.0, 0.0, shadow * (1.0 - saturate(fadeOut)));

    float2 n = sdRoundBoxGrad(p, halfSize, radius);

    float bezel = min(min(halfSize.x, halfSize.y), 16.0 * scale);
    float edge  = saturate(1.0 + d / bezel);  // 0 = deep inside, 1 = at the rim

    float3 col;
    float  alpha = cover;
    if (hasBackdrop > 1.5)
    {   // Native glass: the compositor's live blur is already behind this window, clipped to the
        // same shape. Draw only the adaptive tint layer, rim light, and shadow.
        float t = saturate((p.y + halfSize.y) / (2.0 * halfSize.y));
        col   = isLight ? lerp(float3(0.99, 0.99, 1.00), float3(0.94, 0.94, 0.96), t)
                        : lerp(float3(0.05, 0.05, 0.07), float3(0.01, 0.01, 0.02), t);
        alpha = cover * clamp(isLight ? darkness * 0.85 + 0.12 : darkness, 0.18, 0.92);
    }
    else if (hasBackdrop > 0.5)
    {
        float  bend = pow(edge, 2.2) * refraction * bezel * 0.9;
        float2 at   = pos.xy + n * bend;                       // rim pulls in outside content
        at -= p * 0.05 * refraction * (1.0 - edge);            // centre magnifies a little

        float3 c = frosted(at, blurLod);
        // Chromatic aberration is only perceptible near the refracting rim; skip extra 10 taps across panel interiors.
        if (bend > 0.5)
        {
            float2 fringe = n * (bend * 0.08);
            c.r = frostedR(at + fringe, blurLod);
            c.b = frostedB(at - fringe, blurLod);
        }

        float l = dot(c, float3(0.2126, 0.7152, 0.0722));
        c = lerp(l.xxx, c, 1.25);                              // vibrancy

        float avg = dot(backdrop.SampleLevel(samp, center / canvas, maxLod).rgb, float3(0.2126, 0.7152, 0.0722));
        if (isLight)
        {   // adaptive whitening keeps dark text readable on dark backgrounds
            float veil = lerp(darkness * 0.85, max(darkness * 0.85, 0.80), smoothstep(0.60, 0.15, avg));
            col = lerp(c, float3(0.97, 0.97, 0.98), veil);
        }
        else
        {
            float dark = lerp(darkness, max(darkness, 0.82), smoothstep(0.35, 0.85, avg));
            col = lerp(c, float3(0.02, 0.02, 0.03), dark);
        }
    }
    else
    {
        float t = saturate((p.y + halfSize.y) / (2.0 * halfSize.y));
        col   = isLight ? lerp(float3(0.98, 0.98, 0.99), float3(0.91, 0.91, 0.93), t)
                        : lerp(float3(0.13, 0.13, 0.15), float3(0.03, 0.03, 0.04), t);
        alpha = cover * saturate(opacity);
    }

    // light: Fresnel rim, brighter where the edge faces the light (above, slightly left)
    if (edge > 0.001)
    {
        float facing = saturate(dot(n, float2(-0.41036468, -0.91192151)));
        float e2 = edge * edge;
        float e6 = e2 * e2 * e2;
        col += e6 * (0.08 + 0.40 * facing);
        col += (e6 * e6 * e2) * 0.10;
    }

    float4 glass = float4(saturate(col) * alpha, alpha);
    return (glass + float4(0.0, 0.0, 0.0, shadow) * (1.0 - alpha)) * (1.0 - saturate(fadeOut));
}
