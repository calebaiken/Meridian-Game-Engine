// A rounded box is the Minkowski sum of an inset box and a sphere. Signed
// corner anchors and smooth radial directions let many sizes share one mesh.
// The same vertex path supplies the visible surface and all shadow casters.
void bevelVertex(Vertex v,Instance data,out float3 position,out float3 n,out float3 t,out float4 uv) {
    float3 invSize=sqrt(data.invSq);
    float3 radial=normalize(v.normal.xyz);
    float radius=asfloat(data.options.y);
    float3 q=v.position+(radial-2*v.position)*radius*invSize;

    // Chart U and V retain the original box orientation. Project before
    // tapering so the texture follows the narrowing of the face.
    float3 u=v.tangent.xyz, down=v.uv.xyz;
    float2 st=.5+float2(dot(q,u),dot(q,down));
    uv=st.xyxy;
    position=q;
    n=radial*invSize;
    t=normalize(cross(down,radial))*invSize;

    float slope=v.uv.w-1;
    [branch] if(slope!=0) {
        uint face=data.options.x>>5;
        float3 axis=face<2?float3(1,0,0):face<4?float3(0,1,0):float3(0,0,1);
        axis*=(face&1u)?1:-1;
        float a=dot(q,axis);
        float3 side=q-a*axis;
        float width=1+slope*(.5+a);
        position=a*axis+side*width;
        // Transform tangent by the taper Jacobian and normal by its inverse
        // transpose. The instance matrix that follows includes the box size.
        float along=dot(t,axis);
        t=axis*along+width*(t-axis*along)+side*(slope*along);
        float3 local=radial/invSize;
        n=(local+axis*((width-1)*dot(local,axis)-slope*dot(local,side)))*data.invSq;
    }
}
