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
    float  light;       // 1 = light appearance: frosted white glass
};

Texture2D    backdrop : register(t0);
SamplerState samp     : register(s0);

float sdRoundBox(float2 p, float2 b, float r)
{
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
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

float4 main(float4 pos : SV_Position) : SV_Target
{
    const bool isLight = fmod(light, 2.0) > 0.5;  // light: 0/1, +2 = no drop shadow
    float2 p = pos.xy - center;
    float  d = sdRoundBox(p, halfSize, radius);

    // soft drop shadow, slightly below the pill
    // tight directional elevation (~ 0 4px 12px rgba(0,0,0,.24)): short, below, no wide halo
    float  ds     = sdRoundBox(p - float2(0.0, 4.0 * scale), halfSize, radius);
    float  shadow = light > 1.5 ? 0.0 : (isLight ? 0.14 : 0.24) * exp(-max(ds, 0.0) / (4.0 * scale));

    float cover = saturate(0.5 - d);  // anti-aliased edge
    if (cover <= 0.0)
        return float4(0.0, 0.0, 0.0, shadow);

    // surface normal from the distance field
    const float e = 1.0;
    float2 n = float2(sdRoundBox(p + float2(e, 0), halfSize, radius) - sdRoundBox(p - float2(e, 0), halfSize, radius),
                      sdRoundBox(p + float2(0, e), halfSize, radius) - sdRoundBox(p - float2(0, e), halfSize, radius));
    n = normalize(n + 1e-5);

    float bezel = min(min(halfSize.x, halfSize.y), 16.0 * scale);
    float edge  = saturate(1.0 + d / bezel);  // 0 = deep inside, 1 = at the rim

    float3 col;
    float  alpha = cover;
    if (hasBackdrop > 1.5)
    {   // Native glass: the compositor's live blur is already behind this window, clipped to the
        // same shape. Blending it towards black (or white) by `darkness` is exactly a black (white)
        // layer with alpha = darkness on top, so draw only that tint; rim light and shadow follow.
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

        float3 c;
        c.r = frosted(at + n * bend * 0.08, blurLod).r;        // colour fringe at the rim
        c.g = frosted(at, blurLod).g;
        c.b = frosted(at - n * bend * 0.08, blurLod).b;

        float l = dot(c, float3(0.2126, 0.7152, 0.0722));
        c = lerp(l.xxx, c, 1.25);                              // vibrancy

        float avg  = dot(backdrop.SampleLevel(samp, center / canvas, maxLod).rgb, float3(0.2126, 0.7152, 0.0722));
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
    float facing = saturate(dot(n, normalize(float2(-0.45, -1.0))));
    col += pow(edge, 6.0) * (0.08 + 0.40 * facing);
    col += pow(edge, 14.0) * 0.10;

    float4 glass = float4(saturate(col) * alpha, alpha);
    return (glass + float4(0.0, 0.0, 0.0, shadow) * (1.0 - alpha)) * (1.0 - saturate(fadeOut));
}
