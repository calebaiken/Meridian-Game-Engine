// Local-light coverage is a conservative CPU-generated bit set in screen space.
// Each depth face occupies one atlas cell and uses the same mesh stream as the sun.
struct LocalLight {
    float4 positionRange; // xyz, reciprocal squared range
    float4 colorPower;    // linear RGB, center intensity
    float4 axisOuter;     // spot forward, cosine of outer angle
    float4 shape;         // radius squared, inverse cosine width, spot, first face (-1 if absent)
};
cbuffer LightGrid : register(b2) {
    float4 atlas;
    row_major float4x4 faceProjection[16];
    LocalLight sources[128];
};
Texture2D<uint4> tileLights : register(t10);
Texture2D<float> localDepth : register(t11);

uint cubeFace(float3 d) {
    float3 a=abs(d);
    if(a.x>=a.y && a.x>=a.z)return d.x>=0?0:1;
    if(a.y>=a.z)return d.y>=0?2:3;
    return d.z>=0?4:5;
}
float localVisibility(float3 pointWorld,float3 toLight,float nl,float4 shape) {
    if (!(flags&16u) || shape.w<0) return 1;
    uint face=uint(shape.w)+(shape.z>0?0:cubeFace(-toLight));
    float4 q=mul(float4(pointWorld,1),faceProjection[face]);
    if(q.w<=0)return 1;
    float3 ndc=q.xyz/q.w;
    if(any(abs(ndc.xy)>1.0001) || ndc.z<=0 || ndc.z>=1)return 1;
    uint w,h;
    localDepth.GetDimensions(w,h);
    float2 texel=1.0/float2(w,h);
    float2 cell=float2(face%uint(atlas.x),face/uint(atlas.x))/atlas.xy;
    float2 uv=cell+(ndc.xy*float2(.5,-.5)+.5)/atlas.xy;
    float2 lo=cell+texel*.5,hi=cell+1.0/atlas.xy-texel*.5;
    // Perspective z approaches 1 rapidly. Scale the receiver bias with depth.
    float z=ndc.z-(.000001+(1-ndc.z)*(.0004+.0025*(1-nl)));
    float shadow=0;
    [unroll]for(int y=0;y<2;y++)
        [unroll]for(int x=0;x<2;x++)
            shadow+=localDepth.SampleCmpLevelZero(shadowSampler,
                clamp(uv+(float2(x,y)-.5)*texel,lo,hi),z);
    return .25*shadow;
}

float3 localContribution(int2 pixel,float3 p,float3 n,float3 v,float3 base,float rough,float metal) {
    float3 result=0;
    [branch] if (flags&8u) {
        uint4 active=tileLights.Load(int3(pixel>>4,0));
        [loop]for(uint word=0;word<4;++word) {
            uint candidates=active[word];
            [loop]while(candidates) {
                uint index=32*word+firstbitlow(candidates);
                candidates&=candidates-1;
                LocalLight light=sources[index];
                float3 delta=light.positionRange.xyz-p;
                float d2=dot(delta,delta);
                float limit=d2*light.positionRange.w;
                if(limit>=1)continue;
                float3 l=delta*rsqrt(max(d2,1e-12));
                float nl=dot(n,l);
                if(nl<=0)continue;
                float falloff=saturate(1-limit*limit);
                falloff=falloff*falloff/max(d2,light.shape.x);
                if(light.shape.z>0) {
                    float cone=saturate((dot(-l,light.axisOuter.xyz)-light.axisOuter.w)*light.shape.y);
                    if(cone<=0)continue;
                    falloff*=cone*cone*(3-2*cone);
                }
                float lit=localVisibility(p,l,nl,light.shape);
                float3 weight=light.colorPower.rgb*(falloff*light.colorPower.w*lit);
                if(style>=Realistic)
                    result+=directLobe(base,n,v,l,nl,rough,metal)*weight;
                else if(style==Cartoon)
                    result+=base*.3*(nl<.18?0:nl<.57?.5:1)*weight;
                else
                    result+=base*(.30*nl)*weight;
            }
        }
    }
    return result;
}
