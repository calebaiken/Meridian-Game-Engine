// Scene and material layouts must agree with the C++ structures. DirectXMath uses row vectors.
cbuffer Frame : register(b0) {
    row_major float4x4 vp, invVP, lightVP;
    float4 eyeExposure, sunIntensity, backgroundAmbient;
    float4 resolution; // source XY, destination ZW
    float4 projection; // _11, _22, _33, _43
    float4 sunlight, fog; // sunlight.w maps sun depth differences to penumbra radii in UV
    float4 post; // bloom intensity, threshold, shutter weight, nearest caster depth
    float4 cameraAxis; // world forward, w=1 for fixed orthographic 3D and 2.5D
    float4 pupil; // lens shear XY, focus depth, raster shift X in NDC
    float4 eyeOffset; // world-space pupil XYZ, raster shift Y in NDC
    float4 sunBounds; // conservative light-space XY bounds, including the filter
    uint dimension, style, selected, flags;
};
static const uint Flat=0, Space=2, Pixel32=1, Cartoon=3, Realistic=4, Cinematic=5;
static const float PI=3.14159265;
cbuffer MaterialData : register(b1) {
    float4 colorOpacity, glowNormal, materialParams;
    uint maps, alphaMode, twoSided, unlit;
    float4 uvU[5], uvV[5];
};
Texture2D<float4> mapBase : register(t5);
Texture2D<float4> mapNormal : register(t6);
Texture2D<float4> mapMetalRough : register(t7);
Texture2D<float4> mapOcclusion : register(t8);
Texture2D<float4> mapEmissive : register(t9);
SamplerState mapSampler[5] : register(s3);
Texture2D<float> shadowMap : register(t1);
Texture2D<float4> sceneColor : register(t2);
Texture2D<uint> sceneID : register(t3);
Texture2D<float> sceneDepth : register(t4);
SamplerComparisonState shadowSampler : register(s1);
SamplerState screenSampler : register(s2);
#include "sky.hlsli"

struct Vertex {
    float3 position:POSITION; float4 normal:NORMAL; float4 tangent:TANGENT;
    float4 uv:TEXCOORD0; float4 color:COLOR;
};
struct Instance {
    float4 a:WORLD0; float4 b:WORLD1; float4 c:WORLD2;
    float3 invSq:INV_SQ; uint id:OBJECT_ID;
    float4 tint:TINT; float2 metalEmission:MATERIAL; uint2 options:FLAGS;
};
struct Surface {
    float4 position:SV_Position;
    float3 wp:TEXCOORD0;
    float3 normal:TEXCOORD1;
    float4 uv:TEXCOORD2;
    float4 tangent:TEXCOORD7;
    float4 color:TEXCOORD8;
    nointerpolation float4 tint:TEXCOORD3;
    nointerpolation float2 metalEmission:TEXCOORD4;
    nointerpolation uint2 options:TEXCOORD5;
    nointerpolation uint id:TEXCOORD6;
};
struct Fullscreen { float4 position:SV_Position; float2 uv:TEXCOORD0; };
struct Shaded { float4 color:SV_Target0; uint id:SV_Target1; float3 indirect:SV_Target2; };

Fullscreen fullscreenVS(uint index:SV_VertexID) {
    Fullscreen v;
    v.uv=float2((index<<1)&2,index&2);
    v.position=float4(v.uv*float2(2,-2)+float2(-1,1),1,1);
    return v;
}
#include "bevel.hlsli"
Surface meshVS(Vertex v, Instance data) {
    Surface o;
    float4 p=float4(v.position,1);
    float3 n=v.normal.xyz*data.invSq;
    float3 t=v.tangent.xyz;
    o.uv=v.uv;
    [branch] if(data.options.x&16u) bevelVertex(v,data,p.xyz,n,t,o.uv);
    o.wp=float3(dot(p,data.a),dot(p,data.b),dot(p,data.c));
    o.position=mul(float4(o.wp,1),vp);
    // Parallel lens rays intersect on the focus plane. Keeping the offset
    // out of the world-space translation preserves tiny pupils at distance.
    o.position.xy+=pupil.xy*(o.position.w-pupil.z);
    o.position.xy+=float2(pupil.w,eyeOffset.w)*o.position.w;
    o.tangent=float4(dot(t,data.a.xyz),dot(t,data.b.xyz),dot(t,data.c.xyz),v.tangent.w);
    o.color=v.color;
    o.normal=float3(dot(n,data.a.xyz),dot(n,data.b.xyz),dot(n,data.c.xyz));
    // Only sprites set the flip bits, even when a model has animated alpha.
    if (data.options.x&1) o.uv.x=1-o.uv.x;
    if (data.options.x&2) o.uv.y=1-o.uv.y;
    o.tint=data.tint;
    o.metalEmission=data.metalEmission;
    o.id=data.id;
    o.options=data.options;
    return o;
}
Surface shadowVS(Vertex v, Instance data) {
    Surface o=meshVS(v,data);
    o.position=mul(float4(o.wp,1),lightVP);
    return o;
}
float2 texUV(float4 uv,int idx) {
    float3 p=float3(uvU[idx].w>.5?uv.zw:uv.xy,1);
    return float2(dot(p,uvU[idx].xyz),dot(p,uvV[idx].xyz));
}
float4 readMap(Texture2D<float4> image, Surface i, int idx) {
    float2 uv=texUV(i.uv,idx);
    float2 dx=ddx(uv),dy=ddy(uv);
    float4 value=0;
    [branch] if (i.options.x&4u) {
        const uint bits=i.options.y;
        float2 grid=1+float2(bits&255u,(bits>>8)&255u);
        float2 cell=float2((bits>>16)&255u,bits>>24);
        uint w,h;
        image.GetDimensions(w,h);
        // Material tiling repeats the selected cell, never the entire sheet.
        if(uvU[idx].x>1) uv.x=frac(uv.x);
        if(uvV[idx].y>1) uv.y=frac(uv.y);
        // Clamp the bilinear footprint to this cell's outer texel centers.
        // Whole-image mipmaps contain neighboring cells and are unsuitable here.
        float2 inset=.5*grid/float2(w,h);
        value=image.SampleLevel(mapSampler[idx],(cell+clamp(uv,inset,1-inset))/grid,0);
    } else value=image.SampleGrad(mapSampler[idx],uv,dx,dy);
    return value;
}
float4 baseColor(Surface i) {
    // Animated RGB is in the linear instance tint. MASK, BLEND, ID and
    // shadow passes all consume the same alpha, vertex color and texture.
    float4 factor=(i.options.x&8u)?float4(1,1,1,asfloat(i.options.y)):colorOpacity;
    float4 b=factor*i.color;
    if (maps&1) b*=readMap(mapBase,i,0);
    return b;
}
void shadowPS(Surface i, bool front:SV_IsFrontFace) {
    if(!twoSided && !front)discard;
    if(alphaMode!=0)clip(baseColor(i).a-(alphaMode==1?materialParams.w:.38));
}

#include "sun.hlsli"

// Project the geometric receiver plane into the orthographic sun map.
// Its slope is independent of smooth normals and normal-map perturbations.
float visibility(float3 p,float nl) {
    if(!(flags&2)) return 1;
    float3 light=mul(float4(p,1),lightVP).xyz;
    float3 plane=cross(ddx(light),ddy(light));
    float2 uv=light.xy*float2(.5,-.5)+.5;
    float edge=max(abs(light.x),abs(light.y));
    [branch] if(nl<=0 || edge>=1 || light.z<=0 || light.z>=1 ||
                any(light.xy<sunBounds.xy) || any(light.xy>sunBounds.zw)) return 1;
    uint w,h;
    shadowMap.GetDimensions(w,h);
    float2 texel=1.0/float2(w,h);
    // dz/du and dz/dv include the NDC-to-UV scale and vertical flip.
    // Cap their summed magnitude for nearly edge-on or degenerate receivers.
    float2 slope=plane.xy*float2(-2,2)*sign(plane.z)/max(abs(plane.z),1e-14);
    slope*=texel*min(1,6/max(1,abs(slope.x)+abs(slope.y)));
    // Hardware PCF compares four depths to one reference. Each neighbor
    // lies within one texel per axis. The sun rasterizer already supplies
    // at least the larger slope component, capped at .001 in depth.
    float2 magnitude=abs(slope);
    float margin=magnitude.x+magnitude.y-min(.001,max(magnitude.x,magnitude.y));
    float z=light.z-margin-.000008;
    float v=0;
    [unroll] for(int x=-1;x<=1;x++) {
        [unroll] for(int y=-1;y<=1;y++) {
            float2 offset=float2(x,y)*1.22;
            v+=shadowMap.SampleCmpLevelZero(shadowSampler,uv+offset*texel,z+dot(offset,slope));
        }
    }
    float hard=v/9;
    [branch] if(sunlight.w>0) hard=softSunVisibility(uv,z,slope,texel,hard);
    return lerp(hard,1,smoothstep(.84,1,edge));
}
float3 toDisplay(float3 c) {
    return lerp(12.92*c,1.055*pow(max(c,0),1/2.4)-.055,step(.0031308,c));
}
float3 fromDisplay(float3 c) {
    return lerp(c/12.92,pow(max((c+.055)/1.055,0),2.4),step(.04045,c));
}
bool filmic(){ return dimension!=Flat && style>=Realistic; }
bool fixedView(){ return cameraAxis.w>0; }
// Device Z is affine in eye-space Z for an orthographic lens.
float axialDepth(float z){ return (z-projection.w)/projection.z; }
// Unlit artwork and the editor backdrop specify output colors. Invert the
// display curve so the single final transform preserves those colors.
float3 displayLinearToScene(float3 y) {
    y=saturate(y);
    if (!filmic())return y/eyeExposure.w;
    float3 a=2.51-2.43*y,b=.03-.59*y;
    return (sqrt(b*b+.56*a*y)-b)/(2*a*eyeExposure.w);
}
float3 tonemap(float3 c) {
    c*=eyeExposure.w;
    if(!filmic())return toDisplay(saturate(c));
    return toDisplay(saturate(c*(2.51*c+.03)/(c*(2.43*c+.59)+.14)));
}
float3 fresnel(float3 f0,float cosine) {
    return f0+(1-f0)*pow(1-saturate(cosine),5);
}
// Cook-Torrance with a GGX normal distribution and height-correlated Smith
// visibility. The analytic sky and broad light lobes approximate reflections.
float3 directLobe(float3 base,float3 n,float3 v,float3 l,float nl,float rough,float metal) {
    float3 h=normalize(l+v+1e-7);
    float nv=max(.0001,saturate(dot(n,v))), nh=saturate(dot(n,h));
    rough=clamp(rough,.055,1);
    float a=rough*rough, a2=a*a;
    float denominator=nh*nh*(a2-1)+1;
    float D=a2/max(.0000001,PI*denominator*denominator);
    float G=.5/max(.0001,nl*sqrt(nv*nv*(1-a2)+a2)+nv*sqrt(nl*nl*(1-a2)+a2));
    float3 f0=lerp(.04,base,metal), f=fresnel(f0,dot(v,h));
    float3 diffuse=base*(1-metal);
    return ((1-f)*diffuse/PI+D*G*f)*nl;
}
#include "lights.hlsli"
float3 pbr(float3 base,float3 n,float3 v,float nl,float lit,float rough,float metal,float ao,
           out float3 indirect) {
    float3 direct=directLobe(base,n,v,sunIntensity.xyz,nl,rough,metal)*lit*sunIntensity.w*sunlight.rgb;
    float3 f0=lerp(.04,base,metal);
    float3 diffuse=base*(1-metal);
    float nv=max(.0001,saturate(dot(n,v)));
    rough=clamp(rough,.055,1);
    float3 r=reflect(-v,n);
    float3 ground=float3(.17,.128,.131),sky=float3(.57,.72,1.02);
    float3 hemisphere=lerp(ground,sky,.5+.5*n.y);
    float3 reflected=lerp(ground,sky,smoothstep(-.1-rough,.18+rough,r.y));
    float peak=pow(saturate(dot(r,normalize(float3(.89,.42,-.27)))),lerp(135,2,rough));
    float horizon=exp(-abs(r.y)*8);
    reflected+=(peak*5+horizon*.75)*(1-.72*rough);
    float3 ambient=hemisphere*diffuse+reflected*fresnel(f0,nv)*(1-.58*rough);
    [branch] if ((flags&32u)!=0) {
        float3 irradiance=skyDiffuse(n)*diffuse*(1-fresnel(f0,nv));
        ambient=irradiance+skySpecular(r,nv,rough,f0);
    }
    indirect=ambient*backgroundAmbient.w*ao;
    return direct+indirect;
}
Shaded surfacePS(Surface i, bool front:SV_IsFrontFace) {
    if(!twoSided && !front)discard;
    float4 texel=baseColor(i);
    if(alphaMode==1)clip(texel.a-materialParams.w);
    if(alphaMode==2)clip(texel.a-.001);
    float3 base=texel.rgb*i.tint.rgb;
    float3 emission=glowNormal.rgb;
    if(maps&16)emission*=readMap(mapEmissive,i,4).rgb;
    emission+=base*i.metalEmission.y;
    float3 outColor,indirect=0;
    if(unlit || dimension==Flat) {
        outColor=filmic()?displayLinearToScene(base*eyeExposure.w)+emission:base+emission;
    } else {
        float3 v=fixedView() ? -cameraAxis.xyz : normalize((eyeExposure.xyz-i.wp)+eyeOffset.xyz);
        float3 n=normalize(i.normal);
        if(maps&2) {
            float3 normalSample=readMap(mapNormal,i,1).xyz*2-1;
            normalSample.xy*=glowNormal.w;
            if(i.options.x&1u)normalSample.x=-normalSample.x;
            if(i.options.x&2u)normalSample.y=-normalSample.y;
            float3 tangent=i.tangent.xyz-n*dot(n,i.tangent.xyz);
            tangent*=rsqrt(max(dot(tangent,tangent),1e-16));
            float3 bitangent=cross(n,tangent)*sign(i.tangent.w);
            n=normalize(normalSample.x*tangent+normalSample.y*bitangent+normalSample.z*n);
        }
        if(dot(v,i.normal)<0)n=-n;
        float nl=saturate(dot(n,sunIntensity.xyz));
        float lit=visibility(i.wp,nl);
        float3 color;
        float rough=i.tint.w,metal=i.metalEmission.x;
        if(style>=Realistic) {
            float2 mr=materialParams.xy;
            if(maps&4)mr*=readMap(mapMetalRough,i,2).bg;
            float ao=1;
            if(maps&8)ao=lerp(1,readMap(mapOcclusion,i,3).r,materialParams.z);
            rough=mr.y*i.tint.w;
            metal=max(mr.x,i.metalEmission.x);
            color=pbr(base,n,v,nl,lit,rough,metal,ao,indirect);
        } else if(style==Cartoon) {
            float band=nl*lit;
            float3 paint=band<.18?float3(.24,.22,.35):band<.57?float3(.63,.59,.64):float3(1,.94,.88);
            color=base*paint*(.55*backgroundAmbient.w+.26*sunIntensity.w*sunlight.rgb);
            color+=.14*step(.76,1-dot(v,n));
        } else color=base*(backgroundAmbient.w+.30*nl*lit*sunIntensity.w*sunlight.rgb);
        color+=emission+localContribution(int2(i.position.xy),i.wp,n,v,base,rough,metal);
        outColor=color;
    }
    if(fog.w>0 && dimension!=Flat) {
        float path=fixedView() ? axialDepth(i.position.z) : length((eyeExposure.xyz-i.wp)+eyeOffset.xyz);
        float transmission=exp(-fog.w*path);
        outColor=lerp(fog.rgb,outColor,transmission);
        indirect*=transmission;
    }
    Shaded s;
    s.color=float4(min(outColor,64000),alphaMode==2?texel.a:1);
    s.id=i.id;
    // Saturated channels no longer retain the direct/indirect split.
    s.indirect=outColor<64000 ? indirect : 0;
    return s;
}

float2 lines(float2 p,float2 footprint,float width) {
    return 1-smoothstep(width-.48,width+.48,abs(frac(p+.5)-.5)/max(footprint,.000001));
}
float lattice(float2 p,float2 footprint,float spacing) {
    float2 k=lines(p/spacing,footprint/spacing,.44);
    float2 m=lines(p/(spacing*5),footprint/(spacing*5),.59);
    return max(.38*max(k.x,k.y),max(m.x,m.y));
}
float4 backdropPS(Fullscreen input):SV_Target {
    float2 ndc=input.uv*float2(2,-2)+float2(-1,1);
    ndc-=float2(pupil.w,eyeOffset.w);
    float3 bg=backgroundAmbient.rgb;
    bg=bg*(1.03+.16*ndc.y-.08*dot(ndc,ndc))+float3(.013,.01,.022)*(1-saturate(length(ndc)));
    if(!(flags&65))return float4(displayLinearToScene(fromDisplay(bg)),1);
    float2 ray=ndc-pupil.xy;
    float4 a=mul(float4(ray,0,1),invVP);
    float3 origin=a.xyz/a.w, dir=cameraAxis.xyz;
    if(!fixedView() && dimension!=Flat) {
        // The first two VP columns are the scaled right/up axes. Construct
        // the world ray without subtracting two large translated positions.
        float2 slope=ray/(projection.xy*projection.xy);
        dir=normalize(dir+mul((float3x3)vp,float3(slope,0)));
        origin+=eyeOffset.xyz;
    }
    float3 background=flags&64u?min(skyBackground(dir),64000):displayLinearToScene(fromDisplay(bg));
    if(!(flags&1))return float4(background,1);
    bool ground=dimension==Space;
    float denom=ground?dir.y:dir.z;
    float t=-(ground?origin.y:origin.z)/(abs(denom)>.00001?denom:.00001);
    float3 hit=origin+dir*t;
    float2 p=ground?hit.xz:hit.xy;
    float2 footprint=max(fwidth(p),.000001);
    float level=log10(max(.0001,min(footprint.x,footprint.y)*54));
    float spacing=pow(10,floor(level));
    float grid=lerp(lattice(p,footprint,spacing),lattice(p,footprint,spacing*10),smoothstep(.04,.92,frac(level)));
    float2 axis=1-smoothstep(.42,1.44,abs(p)/footprint);
    // A parallel grid has a fixed texel footprint. Only clip it at the
    // near and far planes, even when the eye is far from the focus.
    float fade=fixedView() ? ((t>=0 && t<=1/projection.z) ? 1 : 0)
                           : (t<0?0:smoothstep(0,.33,abs(denom))*saturate(1-t/1900));
    float3 ink=bg+grid*float3(.15,.139,.145);
    ink=lerp(ink,ground?float3(.25,.46,.73):float3(.31,.67,.52),axis.x*.81);
    ink=lerp(ink,float3(.76,.31,.39),axis.y*.86);
    if(ground) {
        float sunlightVisibility=visibility(hit,1);
        if(t>0) ink*=.69+.31*sunlightVisibility;
    }
    float3 paint=displayLinearToScene(fromDisplay(ink));
    if(flags&64u) {
        fade*=max(grid,max(axis.x,axis.y));
    }
    return float4(lerp(background,paint,fade),1);
}

int2 clampPixel(int2 p) { return clamp(p,int2(0,0),int2(resolution.xy)-1); }
uint objectAt(int2 p) { return sceneID.Load(int3(clampPixel(p),0)); }
float3 colorAt(int2 p) { return sceneColor.Load(int3(clampPixel(p),0)).rgb; }
float depthAt(int2 p) {
    float z=sceneDepth.Load(int3(p,0));
    return fixedView() ? axialDepth(z) : projection.w/(z-projection.z);
}
float3 sampleOffset(int2 p,int2 offset,float centerZ,float2 pixelSize,float2 ray) {
    // Use the same pixel for the ray displacement and the depth lookup.
    // Offscreen rays otherwise invent a lip along a tilted plane.
    int2 q=clampPixel(p+offset);
    float z=depthAt(q),dz=z-centerZ;
    // Subtract in the local tangent frame. A depth change moves along the
    // perspective ray, while the image-plane displacement scales with z.
    return float3((q-p)*pixelSize*(fixedView()?1:z)+ray*dz,dz);
}
// Estimate small-scale contact shading from depth. Reject discontinuities
// when estimating the tangent plane and attenuate occlusion in world units.
float occlusion(int2 p,float centerZ) {
    float2 pixelSize=float2(2,-2)/(resolution.xy*projection.xy);
    float2 ray=fixedView()?0:(p+.5)*pixelSize+
        (float2(-1,1)-pupil.xy-float2(pupil.w,eyeOffset.w))/projection.xy;
    float3 l=-sampleOffset(p,int2(-1,0),centerZ,pixelSize,ray);
    float3 r=sampleOffset(p,int2(1,0),centerZ,pixelSize,ray);
    float3 b=-sampleOffset(p,int2(0,-1),centerZ,pixelSize,ray);
    float3 t=sampleOffset(p,int2(0,1),centerZ,pixelSize,ray);
    // A clamped neighbor at the center has no usable tangent.
    bool left=p.x>0 && (p.x+1>=resolution.x || abs(l.z)<abs(r.z));
    bool bottom=p.y>0 && (p.y+1>=resolution.y || abs(b.z)<abs(t.z));
    float3 n=cross(left?l:r,bottom?b:t);
    n*=rsqrt(max(dot(n,n),1e-20));
    float radius=clamp(resolution.y*projection.y*.17/(fixedView()?1:centerZ),2,47);
    float sum=0;
    // Sample four quadrants at each distance. Small, stable rotations hide
    // radial steps without reorienting the entire kernel at every pixel.
    static const float2 ring[3]={float2(.9396926,.3420201),float2(.4226183,.9063078),
                                 float2(.8191520,.5735764)};
    float phase=.32*(frac(52.982*frac(dot(float2(p),float2(.06711,.00584))))-.5);
    [unroll] for(int k=0;k<3;k++) {
        float2 dir=ring[k]+phase*float2(-ring[k].y,ring[k].x);
        int2 offset=int2(round(dir*(1.9+radius*(k+.5)/3)));
        [unroll] for(int j=0;j<4;j++) {
            float3 delta=sampleOffset(p,offset,centerZ,pixelSize,ray);
            float d2=dot(delta,delta);
            sum+=max(0,dot(n,delta)*rsqrt(d2+1e-9)-.085)*saturate(1-d2*5);
            offset=int2(-offset.y,offset.x);
        }
    }
    return min(.48,sum*.105);
}
// Subtract the occluded part of the incident environment before adding
// translucent layers. Only opaque/MASK fragments supply depth and light.
[earlydepthstencil]
float4 contactPS(Fullscreen input):SV_Target {
    int2 p=int2(input.position.xy);
    float3 indirect=sceneColor.Load(int3(p,0)).rgb;
    float z=depthAt(p);
    bool lit=any(indirect);
    float blocked=0;
    [branch] if(lit) blocked=occlusion(p,z);
    // Reuse the two directly adjacent estimates in this 2x2 pixel quad.
    // Reject depth breaks, transparent background and unlit neighbors.
    float2 tap=float2(blocked,lit?z:-1);
    float2 dx=ddx_fine(tap)*((p.x&1)?-1:1);
    float2 dy=ddy_fine(tap)*((p.y&1)?-1:1);
    float2 w=saturate(1-abs(float2(dx.y,dy.y))*25);
    blocked+=dot(w,float2(dx.x,dy.x))/(1+w.x+w.y);
    if(!lit || blocked<=0) discard;
    return float4(indirect*blocked,0);
}

#include "bloom.hlsli"
float3 filteredColor(float2 uv) {
    float3 color;
    if(resolution.y>resolution.w*1.12) {
        // Four bilinear samples integrate the supersampled image.
        float2 off=.26/resolution.zw;
        color=.25*(sceneColor.SampleLevel(screenSampler,uv+off,0).rgb+
                   sceneColor.SampleLevel(screenSampler,uv-off,0).rgb+
                   sceneColor.SampleLevel(screenSampler,uv+float2(off.x,-off.y),0).rgb+
                   sceneColor.SampleLevel(screenSampler,uv+float2(-off.x,off.y),0).rgb);
    } else color=sceneColor.SampleLevel(screenSampler,uv,0).rgb;
    return color;
}
uint4 neighbors(int2 p) {
    int d=max(1,(int)round(1.48*resolution.y/resolution.w));
    return uint4(objectAt(p+int2(d,0)),objectAt(p-int2(d,0)),
                 objectAt(p+int2(0,d)),objectAt(p-int2(0,d)));
}
static const float3 inkColor=float3(.086,.055,.115);
// Depth and silhouettes belong to this instant. Blending those buffers
// or applying the final tap's contours would leave stationary ghosts.
float4 accumulatePS(Fullscreen input):SV_Target {
    int2 p=clampPixel(int2(input.uv*resolution.xy));
    float3 c=style<=Pixel32 ? colorAt(p) : filteredColor(input.uv);
    if(style==Cartoon) {
        uint id=objectAt(p);
        if(id && any(neighbors(p)!=id)) c=displayLinearToScene(fromDisplay(inkColor));
    }
    return float4(c,1)*post.z;
}
float4 finishPS(Fullscreen input):SV_Target {
    int2 p=clampPixel(int2(input.uv*resolution.xy));
    bool retro=style<=Pixel32;
    float3 c;
    if(retro) {
        float steps=style==0?15:63;
        // Resolve the palette to integer display codes before the final
        // UNORM write. Fractional codes near a half can vary by adapter.
        float3 index=round(tonemap(colorAt(p))*steps);
        c=round(index*255.0/steps)/255.0;
    } else {
        c=filteredColor(input.uv);
        [branch] if(post.x>0) c+=post.x*bloomColor.SampleLevel(screenSampler,input.uv,0);
        c=tonemap(c);
    }
    [branch] if(selected || (style==Cartoon && post.z==0)) {
        uint id=objectAt(p);
        uint4 adjacent=neighbors(p);
        if(any(adjacent!=id)) {
            if(selected && (id==selected||any(adjacent==selected)))
                c=float3(1,.77,.36);
            else if((flags&4u) && ((id|adjacent.x|adjacent.y|adjacent.z|adjacent.w)&0x80000000u))
                c=float3(.99,.76,.83);
            else if(style==Cartoon && id) c=inkColor;
        }
    }
    return float4(c,1);
}
