#version 450
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform Params {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec2 canvas;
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
    vec4 clothTint;
    vec4 bindingTint;
} u;
layout(binding = 1) uniform sampler2D currentMap;
layout(binding = 2) uniform sampler2D nextMap;
const float pi = 3.14159265;

// Coverage in device pixels, including fractional compositor scaling.
float coverage(float distance) {
    return clamp(0.5 - distance / max(fwidth(distance),0.000001),0.0,1.0);
}
float rounded(vec2 p, vec2 size, float r) {
    vec2 q = abs(p-size*0.5)-size*0.5+r;
    return min(max(q.x,q.y),0.0)+length(max(q,vec2(0.0)))-r;
}
float bindingDip(float spine, bool bottom) {
    if (u.columns < 2.0) return 7.5*exp(-spine/9.0);
    return (bottom ? 2.0 : 0.0) + 6.8*exp(-spine/8.0);
}

// The cloth rolls over the spine and recedes into the joints on either
// side. Only the tail of the book exposes the lining under the paper.
vec3 bookCloth(vec2 p, float spine, float y, bool bottom) {
    float stitch = sin(p.x*2.7)*sin(p.y*2.6);
    if (u.columns < 2.0)
        return u.clothTint.rgb*(0.88+0.29*stitch-0.48*exp(-spine/10.0));
    float crown = 1.0-smoothstep(0.0,21.0,spine);
    float joint = 1.0-smoothstep(2.0,16.0,abs(spine-23.0));
    float light = (0.86+0.53*crown-0.72*joint)*(1.0+0.28*stitch);
    float seam = (bottom ? 5.7+2.3*smoothstep(25.0,37.0,spine) : 8.2)+2.8*crown-y;
    vec3 cloth = u.clothTint.rgb*light*smoothstep(-0.6,3.6,seam);
    if (!bottom) return cloth;
    vec3 lining = u.bindingTint.rgb*(0.27+0.78*exp(-spine/6.0));
    return mix(cloth,lining,smoothstep(0.0,1.3,-seam));
}

// Signed distances to the edges in the sheet's own coordinates. The same
// cut follows the paper around the roll, even across the opposite page.
vec2 sheetEdges(vec2 p, float h, float w, float insetY) {
    float dip = u.columns > 1.0 ? (5.5-insetY+bindingDip(abs(p.x)*w,p.y>0.5*h))/w : 0.0;
    return vec2(max(-p.x,p.x-1.0),dip-min(p.y,h-p.y));
}
vec3 tone(vec3 c) {
    return mix(u.inkTint.rgb,u.paperTint.rgb,c);
}
vec2 spreadUV(vec2 p, float h) {
    float x = 1.0 + (p.x - 1.0) / u.columns;
    return clamp(vec2(u.direction > 0.0 ? x : 1.0 - x,p.y/h),0.0,1.0);
}

float foldShadow(float distance) {
    return 0.22*exp(-distance/8.0)+0.07*exp(-distance/22.0);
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

vec4 turn(vec4 base, Roll roll, float h, float trough, float w, float insetY) {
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
    vec2 face = sheetEdges(front,h,w,insetY);
    vec2 reverseEdge = sheetEdges(back,h,w,insetY);
    float frontCoverage = coverage(max(face.x,face.y))*coverage(rim);
    float backCoverage = coverage(max(reverseEdge.x,reverseEdge.y))*coverage(rim)*hinge;
    float raised = smoothstep(0.0,0.12,min(t,1.0-t));
    float curl = sin(angle);
    vec3 ink = tone(texture(currentMap,spreadUV(front,h)).rgb);
    ink *= (1.0-trough)*(1.0-0.16*curl);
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
    float shade = u.columns > 1.0 ? foldShadow(abs(back.x)*w) : trough*(1.0-raised);
    folded *= (1.0-shade)*(1.0-0.025*raised-0.23*curl*curl);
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
    vec2 inset = floor(vec2(25.0,5.5)*scale + 0.5)/scale;
    vec2 inner = size-2.0*inset;
    bool spread = u.columns > 1.0;
    bool bottom = p.y > 0.5*size.y;
    float spine = abs(p.x-u.binding*size.x);
    float edge = rounded(p,size,8.0);
    float alpha = coverage(edge);
    vec3 board = u.boardTint.rgb*(1.0-0.42*exp(1.6*min(0.0,edge)));
    if (spine < (spread ? 0.275 : 0.59)*size.x && y < 17.0)
        board = bookCloth(p,spine,y,bottom);
    // A single page has a cut edge only opposite its bound side.
    float fore = spread ? x : size.x-spine;
    float stepX = clamp((fore-9.0)/3.2,0.0,5.0);
    float depth = floor(stepX);
    float dist = min(fore-8.5,y-(11.0-depth*1.1+bindingDip(spine,bottom)));
    vec3 stack = u.stockTint.rgb*(0.89+depth*0.018-0.35*exp(-fract(stepX)*5.0));
    vec2 uv = (p-inset)/inner;
    float trough = foldShadow(spine);
    bool moving = u.progress>0.0 && u.progress<1.0;
    float w = inner.x/u.columns;
    float h = inner.y/w;
    Roll roll;
    bool revealed = u.progress>=1.0;
    if (moving) {
        roll = locateRoll(uv,h);
        revealed = roll.distanceToBend > 0.0 && roll.point.x > 0.0;
    }
    vec3 resting = revealed ? texture(nextMap,clamp(uv,0.0,1.0)).rgb : texture(currentMap,clamp(uv,0.0,1.0)).rgb;
    vec3 paper = mix(stack,tone(resting)*(1.0-trough),coverage(inset.x-fore));
    vec3 color = mix(board*(1.0-0.46*exp(min(dist,0.0)*0.68)),paper*(1.0-0.23*exp(-max(0.0,dist)*2.0)),coverage(-dist));
    vec4 result = vec4(color*alpha,alpha);
    if (moving) result = turn(result,roll,h,trough,w,inset.y);
    fragColor = result*u.qt_Opacity;
}
