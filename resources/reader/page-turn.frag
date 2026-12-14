#version 450
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform Params {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec2 canvas;
    vec4 spreadRect;
    vec2 inset;
    float columns;
    float progress;
    float direction;
    float anchorY;
    float lift;
    float binding;
    vec4 paperTint;
    vec4 inkTint;
    vec4 stockTint;
    vec4 boardTint;
    vec4 footTint;
    vec4 clothTint;
    vec4 bindingTint;
    vec4 gutterTint;
    float night;
    float overhang;
} u;
layout(binding = 1) uniform sampler2D currentMap;
layout(binding = 2) uniform sampler2D nextMap;
const float pi = 3.14159265;

// Coverage in device pixels, including fractional compositor scaling.
float coverage(float distance) {
    return clamp(0.5 - distance / max(fwidth(distance),0.000001),0.0,1.0);
}
float cornerDistance(vec2 q) {
    return min(max(q.x,q.y),0.0)+length(max(q,vec2(0.0)));
}
float rounded(vec2 p, vec2 size, float r) {
    return cornerDistance(abs(p-size*0.5)-size*0.5+r)-r;
}
// The head and tail expose different amounts of board. Measure both in
// logical book points, independently of the size of the text texture.
float paperCut(float spine, bool bottom) {
    if (u.columns < 2.0)
        return (bottom ? 10.5 : 8.0) + 8.0*exp(-spine/10.5);
    return (bottom ? 7.9 : 5.9) + 5.2*exp(-spine/8.5);
}
float foreInset() {
    return u.columns > 1.0 ? 28.0 : 32.0;
}
float clothExtent(float width) {
    return (u.columns > 1.0 ? 0.275 : 0.59)*width;
}

float fleck(vec2 cell) {
    vec3 v = fract(cell.xyx*vec3(0.1031,0.1137,0.0973));
    v += dot(v,v.yzx+33.33);
    return fract((v.x+v.y)*v.z)-0.5;
}
// Interpolate across grain cells. A fractional pixel shift as the curl
// expands the canvas must not switch the thread to a different colour.
float grain(vec2 p) {
    vec2 cell = floor(p);
    vec2 t = smoothstep(vec2(0.0),vec2(1.0),fract(p));
    return mix(mix(fleck(cell),fleck(cell+vec2(1.0,0.0)),t.x),
               mix(fleck(cell+vec2(0.0,1.0)),fleck(cell+vec2(1.0)),t.x),t.y);
}

// A tightly woven cloth. Fade the fine strands as they approach the
// pixel size. Keep the coarser crossings visible on a standard display.
float weave(vec2 p, float pixel) {
    vec2 st = vec2(p.x-0.32*p.y,p.y);
    float variation = grain(st*0.48);
    vec2 phase = st*vec2(2.26,2.36)+variation*vec2(1.55,-1.1);
    vec2 thread = cos(phase);
    float crossing = 0.15*thread.x + 0.20*thread.x*thread.y + 0.37*variation;
    float fibre = 0.085*cos(2.0*phase.x-0.4*st.y)+0.33*grain(st*1.6);
    return 1.0 + crossing*(1.0-smoothstep(0.90,1.45,pixel))
               + fibre*(1.0-smoothstep(0.42,0.88,pixel));
}

vec3 bookCloth(vec2 p, float spine, float y, bool bottom, float pixel) {
    float crown = 1.0-smoothstep(0.0,20.0,spine);
    float joint = 1.0-smoothstep(1.0,13.0,abs(spine-21.0));
    float roll = 1.0-smoothstep(16.0,33.0,spine);
    float rim = y - (bottom ? 0.0 : 2.0*roll);
    float light = 0.25 + 0.78*smoothstep(0.0,2.8,rim);
    light *= 1.0+0.19*crown-0.43*joint;
    // The weave wraps around the rounded back and meets the two boards.
    vec2 thread = vec2(p.x,y-1.8*crown+0.65*joint);
    vec3 cloth = u.clothTint.rgb * weave(thread,pixel) * light;
    if (!bottom) return cloth;
    float seam = y - (u.columns > 1.0 ? 7.3 : 9.9) - 1.3*crown;
    cloth *= 1.0-0.44*roll*smoothstep(-3.0,0.0,seam);
    vec3 lining = u.bindingTint.rgb*(0.55+0.55*crown);
    return mix(cloth,lining,roll*smoothstep(-0.3,1.1,seam));
}

// A stiff insert ends inside the flexible wrap. The extra material folded
// under the foot stays visible even against a floating window's backdrop.
vec3 coverSurface(vec2 p, vec2 size, float spine, float y, float edge,
                  float pixel, bool bottom) {
    vec2 margin = vec2(0.65,0.45);
    float boardEdge = rounded(p-margin,size-2.0*margin-vec2(0.0,1.4),4.45);
    float level = clamp(p.y/size.y,0.0,1.0);
    vec3 board = mix(u.boardTint.rgb,u.footTint.rgb,level);
    board *= 1.0+0.05*grain(p*1.65)+0.032*grain(p*0.75);
    float extent = clothExtent(size.x);
    if (spine < extent+pixel && y < 22.0) {
        vec3 cloth = bookCloth(p,spine,y,bottom,pixel);
        float seam = spine-extent;
        board = mix(cloth,board,smoothstep(-0.5*pixel,0.5*pixel,seam));
        board *= 1.0-0.28*exp(-abs(seam)/0.75);
    }
    float joint = 1.0-smoothstep(15.0,26.0,spine);
    float bevel = 1.0+0.055*exp(-abs(boardEdge+0.65)/0.65);
    float lip = 0.61+0.30*smoothstep(0.1,1.65,-edge);
    float wrap = smoothstep(-0.6*pixel,0.6*pixel,boardEdge);
    return board*mix(mix(bevel,lip,wrap),1.0,joint);
}

// The exposed groups of leaves get narrower towards the cover. The
// fore-edge on a single page has a little more room than on a spread.
// Each pair gives the inset from the board and the step below the top sheet.
const vec2 spreadLedges[6] = vec2[](
    vec2(11.0,10.5), vec2(12.5,9.0), vec2(14.0,7.5),
    vec2(16.5,6.0), vec2(19.5,4.0), vec2(23.0,2.0));
const vec2 singleLedges[6] = vec2[](
    vec2(12.5,12.5), vec2(14.0,10.5), vec2(16.0,8.5),
    vec2(19.0,6.0), vec2(22.5,3.5), vec2(26.5,1.5));

vec3 bookEdge(vec3 paper, vec2 p, vec2 size, float spine, float fore,
              float y, float edge, float pixel, bool bottom) {
    if (fore > 34.0 && y > 22.0) return paper;
    float cut = paperCut(spine,bottom);
    float gap = cut-y;
    vec3 block = paper;
    if (fore < foreInset()+pixel) {
        bool spread = u.columns > 1.0;
        gap = cornerDistance(vec2(foreInset()-fore,gap));
        // Work outwards, projecting the shadow of each overhang onto the
        // leaf immediately below it. Carry it round the stepped corners.
        for (int i=5; i>=0; --i) {
            vec2 ledge = spread ? spreadLedges[i] : singleLedges[i];
            float below = cornerDistance(vec2(ledge.x-fore,cut+ledge.y-y));
            float reveal = clamp(0.5 + gap/pixel,0.0,1.0);
            // The broad outer cut catches light. The thin shadow is only
            // on the side facing the next group, never a symmetric groove.
            float contact = 1.0-smoothstep(-0.25,1.7,gap);
            float light = 0.79 + 0.041*float(i) - 0.29*contact;
            float rim = 1.0-smoothstep(0.0,0.5+pixel,abs(below));
            float dark = 0.69 - 0.034*float(i) - 0.27*contact + 0.58*rim;
            vec3 stock = u.stockTint.rgb * mix(light,dark,u.night);
            block = mix(block,stock,reveal);
            gap = min(gap,below);
        }
    }
    block *= 1.0-0.14*exp(2.7*min(0.0,gap));
    if (gap < -0.5*pixel) return block;

    vec3 board = coverSurface(p,size,spine,y,edge,pixel,bottom);
    // Pages cast a longer shadow over the foot than over the head.
    float corners = 1.0-smoothstep(0.0,foreInset(),fore);
    float underneath = bottom ? smoothstep(9.0,20.0,fore)*(1.0-smoothstep(8.0,13.0,y-cut)) : 0.0;
    float occlusion = mix(0.38,0.72,underneath)*exp(-max(gap,0.0)/mix(1.25,3.1,underneath));
    // A tight contact line follows the cuts where paper meets the board.
    occlusion += (1.0-occlusion)*0.26*corners*exp(-max(gap,0.0)/pixel);
    board *= 1.0-occlusion;
    return mix(board,block,clamp(0.5-gap/pixel,0.0,1.0));
}

// Signed distances to the edges in the sheet's own coordinates. The same
// cut follows the paper around the roll, even across the opposite page.
vec2 sheetEdges(vec2 p, float h, float w, vec2 inset) {
    // A single page can be pulled from either side of a fixed binding.
    bool spread = u.columns > 1.0;
    bool reversed = !spread && ((u.direction > 0.0) == (u.binding > 0.5));
    float x = reversed ? 1.0-p.x : p.x;
    float spine = abs(x*w+(spread ? 0.0 : inset.x));
    float dip = (paperCut(spine,p.y>0.5*h)-inset.y)/w;
    float fore = 1.0-(foreInset()-inset.x)/w;
    return vec2(max(-x,x-fore),dip-min(p.y,h-p.y));
}
vec3 tone(vec3 c) {
    return mix(u.inkTint.rgb,u.paperTint.rgb,c);
}
vec2 spreadUV(vec2 p, float h) {
    float x = 1.0 + (p.x - 1.0) / u.columns;
    return clamp(vec2(u.direction > 0.0 ? x : 1.0 - x,p.y/h),0.0,1.0);
}

// The paper rolls away from the seam across a 65-point gutter. In dark
// themes a small reflection on the shoulders defines the fold.
vec3 foldLight(float d) {
    bool spread = u.columns > 1.0;
    float t = max(0.0,1.0-d/(spread ? 32.5 : 48.0));
    float shade = t*t*(1.4-0.4*t);
    float crease = 1.0-smoothstep(0.2,1.9,d);
    float sheen = spread ? u.night*0.18*16.0*shade*shade*(1.0-shade)*(1.0-shade) : 0.0;
    return mix(vec3(1.0),u.gutterTint.rgb,shade) + sheen - 0.024*crease;
}

struct Roll {
    vec2 point;
    vec2 normal;
    float radius;
    float distanceToBend;
};

Roll locateRoll(vec2 uv, float h) {
    float t = u.progress;
    vec2 p = vec2(1.0 + ((u.direction > 0.0 ? uv.x : 1.0-uv.x) - 1.0)*u.columns,uv.y*h);
    float y0 = u.anchorY*h;
    // Up to 45 degrees the reflected outer edge keeps its vertical order.
    // Its overhang is at most 2*t*abs(slope) leaf widths, bounded by lift.
    float slope = clamp(-u.lift/(2.0*t),-1.0,1.0)*smoothstep(0.0,0.06,t);
    float arm = slope > 0.0 ? h-y0 : y0;
    // Keep the start of the bend on the free side of BOTH spine endpoints.
    // The cylinder consumes half its arc before the nominal crease.
    float radius = min(0.084,0.46*min(t,1.0-t));
    float reach = 1.0-t-0.5*pi*radius;
    float limit = 2.0*reach/(arm+sqrt(arm*arm+4.0*t*reach));
    slope = clamp(slope,-limit,limit);
    vec2 normal = normalize(vec2(1.0,slope));
    float r = radius*normal.x;
    float axis = normal.x-t/normal.x-0.5*pi*r;
    return Roll(p,normal,r,dot(p-vec2(0.0,y0),normal)-axis);
}

vec4 turn(vec4 base, Roll roll, float h, vec3 lighting, float w, vec2 inset) {
    float t = u.progress;
    vec2 p = roll.point;
    vec2 normal = roll.normal;
    float r = roll.radius;
    float d = roll.distanceToBend;
    // In single-page mode a leaf disappears behind its fixed spine.
    float hinge = u.columns > 1.0 ? 1.0 : coverage(-p.x);
    float angle = asin(clamp(d/r,0.0,1.0));
    // Invert both intersections with the cylinder. Texture coordinates come
    // from the original flat paper's arc length on each face.
    vec2 back = p+((pi-angle)*r-min(d,0.0)-d)*normal;
    vec2 front = p+(angle*r-max(d,0.0))*normal;
    float rim = d-r;
    vec2 face = sheetEdges(front,h,w,inset);
    vec2 reverseEdge = sheetEdges(back,h,w,inset);
    float frontCoverage = coverage(max(face.x,face.y))*coverage(rim);
    float backCoverage = coverage(max(reverseEdge.x,reverseEdge.y))*coverage(rim)*hinge;
    float raised = smoothstep(0.0,0.12,min(t,1.0-t));
    float curl = sin(angle);
    vec3 ink = tone(texture(currentMap,spreadUV(front,h)).rgb);
    ink *= lighting*(1.0-0.16*curl);
    // The portion still lying on the stack already has its exact silhouette,
    // edge lighting and gutter. Only paint the lifted front a second time.
    vec4 paper = d <= 0.0 ? base : mix(base,vec4(ink,1.0),frontCoverage);
    // The rolled edge is nearer to the receiving page than the lifted tip.
    float distance = length(max(vec3(rim,reverseEdge),0.0));
    float softness = mix(0.30,0.52,smoothstep(-1.0,1.0,-d/r));
    float shadow = exp(-distance/(softness*r));
    paper.rgb *= 1.0-0.36*shadow*hinge*raised;
    vec3 print = texture(currentMap,spreadUV(back,h)).rgb;
    vec3 reverse = u.columns > 1.0
        ? texture(nextMap,spreadUV(vec2(-back.x,back.y),h)).rgb
        : vec3(0.993,0.986,0.961);
    // Only the ink on this sheet can show through its reverse. Its bound
    // edge moves with the paper, independent of the gutter underneath.
    vec3 folded = tone(mix(reverse,print,0.085*raised));
    vec3 reflected = u.columns > 1.0 ? foldLight(abs(back.x)*w) : mix(lighting,vec3(1.0),raised);
    folded *= reflected*(1.0-0.025*raised-0.23*curl*curl);
    folded += 0.035*curl*exp(-12.0*(curl-0.48)*(curl-0.48));
    return mix(paper,vec4(folded,1.0),backCoverage);
}

void main() {
    vec2 p = qt_TexCoord0*(u.canvas+2.0*u.inset)-u.inset;
    float scale = clamp(min(u.canvas.x/(512.0*u.columns),u.canvas.y/748.0),0.75,1.6);
    vec2 size = u.canvas/scale;
    p /= scale;
    float x = min(p.x,size.x-p.x);
    float y = min(p.y,size.y-p.y);
    vec2 inset = u.spreadRect.xy/scale;
    vec2 inner = u.spreadRect.zw/scale;
    bool spread = u.columns > 1.0;
    bool bottom = p.y > 0.5*size.y;
    float spine = abs(p.x-u.binding*size.x);
    // Let the sheath project just beyond the boards on the desktop.
    // Fullscreen crops the foot flush with the physical screen edge.
    float foot = u.overhang*smoothstep(-1.5,1.5,spine-clothExtent(size.x));
    float edge = rounded(p,size-vec2(0.0,foot),5.0);
    float alpha = coverage(edge);
    float pixel = max(fwidth(p.x),0.001);
    float fore = spread ? x : size.x-spine;
    vec2 uv = (p-inset)/inner;
    vec3 lighting = foldLight(spine);
    bool moving = u.progress>0.0 && u.progress<1.0;
    float w = inner.x/u.columns;
    float h = inner.y/w;
    Roll roll;
    bool revealed = u.progress>=1.0;
    if (moving) {
        roll = locateRoll(uv,h);
        revealed = roll.distanceToBend > 0.0 && roll.point.x > 0.0;
    }
    // The spread already contains device-pixel coverage. Fractional window
    // scaling must not filter it again. Only the curved sheet needs filtering.
    ivec2 grid = textureSize(currentMap,0);
    ivec2 cell = clamp(ivec2(uv*vec2(grid)),ivec2(0),grid-1);
    vec3 resting = revealed ? texelFetch(nextMap,cell,0).rgb : texelFetch(currentMap,cell,0).rgb;
    vec4 result = vec4(0.0);
    if (alpha > 0.0) {
        vec3 color = bookEdge(tone(resting)*lighting,p,size,spine,fore,y,edge,pixel,bottom);
        result = vec4(color*alpha,alpha);
    }
    if (moving) result = turn(result,roll,h,lighting,w,inset);
    fragColor = result*u.qt_Opacity;
}
