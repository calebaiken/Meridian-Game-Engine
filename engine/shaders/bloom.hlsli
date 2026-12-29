// The first pass removes energy below the threshold while preserving hue.
// Use a linear-light pyramid so a camera exposure change does not alter the
// threshold. Every filter and the blend between scales have unit DC gain.
Texture2D<float3> bloomColor : register(t15);

float3 gatherBloom(float2 uv,bool extract) {
    uint w,h;
    sceneColor.GetDimensions(w,h);
    float2 halfStep=.5/float2(w,h);
    float3 sum=0;
    [unroll] for(int y=-1;y<=1;y+=2) {
        [unroll] for(int x=-1;x<=1;x+=2) {
            float3 sampleColor=sceneColor.SampleLevel(screenSampler,uv+float2(x,y)*halfStep,0).rgb;
            if(extract) {
                float peak=max(sampleColor.r,max(sampleColor.g,sampleColor.b));
                sampleColor*=saturate((peak-post.y)/max(peak,1e-6));
            }
            sum+=sampleColor;
        }
    }
    return .25*sum;
}
float4 bloomExtractPS(Fullscreen input):SV_Target {
    return float4(gatherBloom(input.uv,true),1);
}
float4 bloomReducePS(Fullscreen input):SV_Target {
    return float4(gatherBloom(input.uv,false),1);
}
float4 bloomExpandPS(Fullscreen input):SV_Target {
    // Bilinear filtering at half-texel offsets forms a tent kernel. Blend
    // directly into the next finer level, without a second set of surfaces.
    return float4(gatherBloom(input.uv,false),.68);
}
