#version 450
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Params {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec2 origin;
    vec2 span;
    vec2 extent;
    float frame;
    float header;
    float scroll;
    float pitch;
    int species;
} u;
layout(binding = 1) uniform sampler2D panelMap;
layout(binding = 2) uniform sampler2D plankMap;
layout(binding = 3) uniform sampler2D detailMap;

const int APPLE = 0, CEDAR = 1, CHERRY = 2;

// Stable phase per physical board, independent of viewport and zoom.
float seed(float index) {
    uint h = uint(int(index)) * 1597334677u + 5237u;
    h = (h ^ (h >> 16)) * 2246822519u;
    h = (h ^ (h >> 13)) * 3266489917u;
    return float((h ^ (h >> 16)) & 65535u) / 65536.;
}

// Subtract the local average so that maple adds only fine fibres.
float fine(vec2 uv, float lod) {
    vec2 p = fract(uv);
    float high = textureLod(detailMap, p, lod).r;
    float low = textureLod(detailMap, p, 3.15).r;
    return clamp((high - low) * 255., -8., 8.);
}

float grain(float across, float along, float lod, bool board) {
    // Per-scan mean, deviation, detail gain and broad band gain.
    vec4 tone = u.species == CEDAR ? vec4(106.8, 16.9, 1.19, .77) :
                u.species == CHERRY ? vec4(182.9, 3.63, .86, .84) :
                                      vec4(129.5, 7.5, .89, .79);
    vec2 p = fract(u.species == CEDAR ? vec2(across, along) : vec2(along, across));
    vec3 weights = u.species == APPLE ? vec3(.21, .72, .07) : vec3(1., 0., 0.);
    float value, base;
    if (board && u.species == APPLE) {
        value = dot(textureLod(plankMap, p, lod).rgb, weights);
        base = dot(textureLod(plankMap, p, 5.).rgb, weights);
    } else {
        value = dot(textureLod(panelMap, p, lod).rgb, weights);
        base = dot(textureLod(panelMap, p, 4.6).rgb, weights);
    }
    float g = (255. * (value - base) * tone.z + (255. * base - tone.x) * (board ? .52 : tone.w)) / tone.y;
    return 2.9 * tanh(g / 2.9) + .12 * g;
}

// Stay five pixels inside the photographed cedar joints in a 1024 px reference.
vec2 stock(float index) {
    const float cuts[15] = float[15](4., 76., 149., 221., 294., 366., 440., 514.,
                                     587., 660., 737., 810., 885., 960., 1027.);
    const int pick[12] = int[12](4, 2, 6, 1, 8, 3, 5, 7, 9, 11, 12, 0);
    int i = pick[int(mod(index, 12.))];
    return vec2(cuts[i] + 5., cuts[i+1] - 5.) / 1024.;
}

float cedar(float index, float x, float y) {
    vec2 bounds = stock(index);
    float along = y / 2760. * (.94 + .115 * seed(index + 34.)) + seed(index + 403.);
    return grain(mix(bounds.x, bounds.y, clamp(x, 0., 1.)), along, .42, false);
}

float veneer(float index, float x, float y, float clearance) {
    float phase = seed(index + 83.) * 6.2831853;
    float v = y / (u.species == APPLE ? 1910. : 2050.);
    float bend = smoothstep(.015, .080, clearance) * .002 * sin(phase + v * 4.8);
    float along = v * (.92 + .15 * seed(index + 376.)) + seed(index + 55.) + .01 * sin(phase + v * 4.);
    return grain(x + bend, along, u.species == APPLE ? 0. : .69, false);
}

float panel(vec2 p) {
    float n;
    if (u.species == CEDAR) {
        float t = (p.x + 48.) / 169.;
        float i = floor(t), x = fract(t);
        n = cedar(i, x, p.y);
        float d = x < .5 ? x : x - 1.;
        if (abs(d) < .035)
            n = mix(cedar(i + (d < 0. ? 1. : -1.), d < 0. ? d : 1. + d, p.y),
                    n, smoothstep(-.035, .035, abs(d)));
    } else {
        // Vary the starting height only in quiet strips that avoid knots.
        vec3 cuts = (u.species == APPLE ? vec3(202., 463., 836.) : vec3(436., 701., 976.)) / 1024.;
        float size = u.species == APPLE ? 1470. : 921.;
        float x = p.x / size + .628 + .007 * sin(p.x / 179.);
        float index = floor(x) * 3., d = 1.;
        for (int i = 0; i < 3; ++i) {
            index += step(cuts[i], fract(x));
            float side = fract(x - cuts[i] + .5) - .5;
            if (abs(side) < abs(d)) d = side;
        }
        n = veneer(index, x, p.y, abs(d));
        float edge = 14. / size;
        if (abs(d) < edge) {
            float other = veneer(index + (d < 0. ? 1. : -1.), x, p.y, abs(d));
            float f = smoothstep(-edge, edge, abs(d));
            n = dot(vec2(n, other), normalize(vec2(f, 1. - f)));
        }
    }
    if (u.species != CHERRY)
        n += .245 * fine(vec2(p.y / 1690. + .003 * sin(p.x / 97.), p.x / 825. + .0018 * sin(p.y / 128.)), .37);
    return n;
}

// The top and front meet at depth = drop = 0. The angle of the growth
// rings affects their spacing on each cut while the length stays common.
float board(float row, float x, float depth, float drop, float lod) {
    float phase = seed(row + 202.);
    float angle = mix(.57, 1.17, seed(row + 128.));
    float radial = depth * sin(angle) + drop * cos(angle);
    float distanceAcross = depth * cos(angle) - drop * sin(angle) + .001 * radial * radial;
    float centre = .065 + .82 * seed(row + 53.);
    float lengthAlong = 2630. + 420. * seed(row + 188.);
    float scale = lengthAlong * .78;
    if (u.species == CEDAR) {
        vec2 limits = stock(row + 2.);
        centre = mix(limits.x, limits.y, .32);
        scale = 3300.;
    } else if (u.species == APPLE) {
        const float cuts[4] = float[4](.097, .467, .747, .16);
        centre = cuts[int(mod(row, 4.))];
        scale = 515.;
    }
    float n = grain(centre + distanceAcross / scale, x / lengthAlong + phase, lod, true);
    vec2 uv = vec2(x / 1460. + phase, distanceAcross / 581. + seed(row + 67.));
    return n + fine(uv, lod * .46) * (u.species == CHERRY ? .21 : .29);
}

float tread(float row, float d, float px) {
    // Integrate along the foreshortened axis of a 96-point board.
    float t = (12. - d) / 12.;
    float width = u.extent.x - 2. * (u.frame + 6.);
    float x = (px - u.extent.x * .5) * width / (width - 48. * t) + u.extent.x * .5;
    float n = 0.;
    for (int j = 0; j < 6; ++j)
        n += board(row, x, t * 96. + float(j) * 1.33 - 3.33, 0., 1.);
    return n / 6.;
}

vec3 surface(vec3 base, float variation) {
    return base + vec3(.56, 1., 1.32) * variation;
}
vec3 shade(vec3 c, float alpha) {
    return mix(c, vec3(42, 5, 0), clamp(alpha, 0., 1.));
}
float falloff(float t) {
    return exp(-.035 * t - .0009 * t * t);
}

// Straight cuts in the square apple scan avoid the crosswise figure in
// the long plank used for shelves. Both faces share the vertical axis and
// meet at rim zero. Project 96 points of depth into the 30-point recess.
float appleUpright(vec2 p, float rim) {
    bool right = p.x > u.extent.x * .5;
    float along = p.y / 2200. + (right ? .61 : .17);
    float across = rim < 0. ? rim : rim * (96. / 30.);
    float cut = right ? .778 : .403;
    float n = grain(cut + across / 2200., along, .55, false);
    return .78 * (n - .95) + .40 * fine(vec2(p.y / 1520., across / 970. + cut), .37);
}

vec3 trim(vec2 p, float rim, float y, float face) {
    if (face > 0. && rim >= 0. && y >= 0.) {
        // Only the projected upper lip of the bottom rail overlaps books.
        if (rim <= 2. * face) discard;
        float t = face / (.5 * u.frame);
        float n = grain(.28 + face / 820., p.x / 1290., .55, true);
        return surface(mix(vec3(238,193,125), vec3(107,60,30), t*t), n * 4.) * (1. - .37 * exp(-rim / 8.));
    }
    float band = clamp(p.y / u.header, 0., 1.);
    float h;
    if (u.species == APPLE && y < 0.) {
        // Rows 372–394 of the square scan have straight fibres running
        // along the rail. Avoid the cross-grain streaks on the shelf plank.
        float n = grain(.372 + p.y / 2000., p.x / 2580. + .12, .46, false);
        h = .86 * (n + .41) + .30 * fine(vec2(p.x / 1520., p.y / 830. + .61), .37);
    } else {
        h = board(94., p.x, 0., (y < 0. ? p.y : u.extent.y - p.y) * 1.55, .65);
    }
    h += .23 * fine(vec2(p.x / 1385., p.y / 460. + .345), .38);
    float v = u.species == APPLE ? appleUpright(p, rim)
                                : grain(.65 + p.x / 1400., p.y / 1480., .55, true);
    float n = mix(h, v, smoothstep(0., 14., min(y, face)));
    vec3 base = mix(vec3(255,207,131), vec3(209,159,94), band) + vec3(5,8,6) * exp(-p.y * .8);
    return surface(base, n * (1. - .32 * band) * 4.4);
}

vec3 shelves(vec2 p, float rim, float y, float face) {
    float z = y + u.scroll;
    float row = floor(z / u.pitch);
    float phase = z - row * u.pitch;
    float d = phase - (u.pitch - 29.);
    float x = max(0., rim - 30.);
    float occlusion = exp(-x / (72. + .126 * u.extent.x));
    float reach = max(0., face - .5 * u.frame);
    if (d >= 0. && d < 28. && rim >= 6.) {
        if (d >= 12.) {
            vec3 c = surface(mix(vec3(254,220,155), vec3(224,181,121), (d - 12.) / 16.),
                             board(row, p.x, 0., d - 12., .52) * 5.3);
            c += vec3(4,10,12) * exp(-abs(d - 14.5));
            if (d >= 27.) c *= .86;
            c *= 1. - .15 * exp(-(rim - 6.) / 7.);
            return shade(c, .49 * falloff(y * 4.));
        }
        float end = rim - 30. + d * 2.;
        if (end >= 0.) {
            vec3 c = surface(mix(vec3(105,63,29), vec3(194,150,94), sqrt(d / 12.)), tread(row, d, p.x) * 4.25);
            c = shade(c, .29 * exp(-end / 12.) + .22 * occlusion);
            if (u.frame > 0.) c = shade(c, .3 * falloff(max(0., reach - 12. + d) * 3.));
            return shade(c, .49 * falloff(y));
        }
    }
    vec3 c;
    if (rim < 30.) {
        float n = u.species == APPLE ? appleUpright(p, rim)
                                    : grain(.52 + rim / 1030., y / 1140. + .35, .55, true);
        c = surface(mix(vec3(121,71,30), vec3(85,42,10), pow(rim / 30., 1.9)), n * 2.);
        c *= 1. - .17 * exp(-(30. - rim) / 2.2);
    } else {
        c = surface(mix(vec3(211,168,101), vec3(93,50,14), occlusion), panel(vec2(p.x,z)) * 8.45 * (1. - .84 * occlusion));
        c = shade(c, .22 * exp(-x / 3.) + .23 * exp(-abs(d) / 3.));
    }
    if (row > 0. && phase < 62.) c = shade(c, .8 * falloff(phase + 1.) * smoothstep(3., 33., rim));
    if (u.frame > 0.) c = shade(c, .3 * falloff(reach * 3.));
    return shade(c, .49 * falloff(y));
}

void main() {
    vec2 p = u.origin + qt_TexCoord0 * u.span;
    float rim = min(p.x, u.extent.x - p.x) - u.frame;
    float y = p.y - u.header;
    float face = u.extent.y - p.y - u.frame;
    vec3 c = u.pitch > 0. ? shelves(p, rim, y, face) : trim(p, rim, y, face);
    fragColor = vec4(c / 255., 1.) * u.qt_Opacity;
}
