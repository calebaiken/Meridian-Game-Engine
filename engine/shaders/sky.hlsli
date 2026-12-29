// Linear light only. Caller supplies unit world directions, the clamped
// screenSampler (s2), PI, and the frame flags that guard these lookups.
cbuffer SkyData : register(b3) {
    float4 skyParams; // cos(yaw), sin(yaw), gain, maximum reflection LOD
    float4 skySH[9];
};
Texture2D<float3> skyPanorama : register(t12);
TextureCube<float3> skyReflections : register(t13);
Texture2D<float2> skyDFG : register(t14);
SamplerState skyLongitude : register(s8);

float3 skyLocal(float3 d) {
    // A positive 90 degree rotation moves a +Z light to world +X.
    return float3(skyParams.x*d.x-skyParams.y*d.z, d.y,
                  skyParams.y*d.x+skyParams.x*d.z);
}
float3 skyBackground(float3 dir) {
    float3 d=skyLocal(dir);
    // Longitude is undefined exactly at either pole. Choose the center.
    float phi=atan2(d.x,(d.x==0 && d.z==0) ? 1 : d.z);
    float2 uv=float2(.5+phi/(2*PI),acos(clamp(d.y,-1,1))/PI);
    return skyParams.z*skyPanorama.SampleLevel(skyLongitude,uv,0);
}
float3 skyDiffuse(float3 n) {
    float3 d=skyLocal(n);
    float3 light=.282094792*skySH[0].xyz;
    light+=.488602512*(d.y*skySH[1].xyz+d.z*skySH[2].xyz+d.x*skySH[3].xyz);
    light+=1.092548431*(d.x*d.y*skySH[4].xyz+d.y*d.z*skySH[5].xyz+d.x*d.z*skySH[7].xyz);
    light+=.315391565*(3*d.z*d.z-1)*skySH[6].xyz;
    light+=.546274215*(d.x*d.x-d.y*d.y)*skySH[8].xyz;
    return skyParams.z*max(light,0);
}
float3 skySpecular(float3 r,float nv,float rough,float3 f0) {
    float2 uv=saturate(float2(nv,rough));
    float2 response=skyDFG.SampleLevel(screenSampler,uv,0);
    float3 radiance=skyReflections.SampleLevel(screenSampler,skyLocal(r),uv.y*skyParams.w);
    return skyParams.z*radiance*(f0*response.x+response.y);
}
