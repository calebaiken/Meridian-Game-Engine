# Projected detail for spheres and cylinders

Use automatic detail when a generated curved primitive should follow a camera or shadow map's pixel budget. Leave it off to retain the authored segment count. The selector measures geometry only. A one-pixel budget bounds projected surface displacement in the specified viewport before lateral clipping and rasterization. A shadow map uses its own texels. Shading, silhouettes cut by the viewport edge, visibility through other surfaces, material maps, shadow filtering, pixel coverage and GPU arithmetic can all affect the final image.

## Editor and scene files

Select a sphere or cylinder. Under **Surface**, choose **Automatic** for **Detail**. Start with a pixel error of 1. A smaller value can produce more triangles. The inspector reports the active count and warns when clipping prevents a bound or the segment limit is reached without meeting the target. **Fixed** restores the previous segment count. Both settings survive save, undo and redo.

The optional `detailPixels` property accepts zero for fixed detail or 0.125 through 16 for automatic detail. Older scenes open with fixed detail. The [command line](automation.md#rendering-reports-and-simulation-limits) exposes the same settings and reports. Changing tessellation leaves primitive physics and imported mesh topology unchanged.

## Native interface

Supply the DirectX row-vector matrix from local primitive coordinates to clip space. The world matrix already includes the full dimensions of the mesh, whose local radius is 0.5.

~~~cpp
#include "engine/curve_detail.hpp"

DirectX::XMFLOAT4X4 localToClip;
DirectX::XMStoreFloat4x4(&localToClip, world * viewProjection);
auto choice = meridian::curveDetail(entity.shape, localToClip, width, height, 1.f);
auto authoredError = meridian::curveError(entity.shape, localToClip, width, height, entity.segments);
~~~

The first call picks the smallest acceptable count in **6, 8, 12, 16, 20, 24, 32, 40, 48, 64, 96, 128**. The second evaluates any integer count from 6 to 128. Both require a sphere or cylinder, finite matrix and positive viewport dimensions. The pixel budget must be finite and positive. Invalid arguments throw `std::invalid_argument`.

| Result flag | Segments | Meaning of `errorPixels` |
| --- | --- | --- |
| `guaranteed` | First passing level | The bound meets the budget. A shape wholly excluded by one depth half-space gives zero and six segments. |
| `saturated` | 128 | The finite upper bound still exceeds the budget. The observed error may be smaller. |
| `clipped` | 128 | Depth clipping or unsafe perspective division prevents certification. The bound is positive infinity. |

Exactly one flag is set per pass. Report clipping separately from finite maxima. A perspective divide by a small positive depth can amplify errors, and a near plane can remove an entire triangle mesh while leaving part of the smooth surface visible. For example, a sphere of radius 0.010 m centered 0.015003 m from a camera with a 0.025 m near plane extends 3 µm into view. With one face aimed down the optical axis, even 128 segments can leave every vertex short of the plane.

### Combining passes

Evaluate only passes that draw the object, including shadow casters outside the camera. Use the camera output dimensions, the sun viewport, and each active point or spot shadow face's individual tile size. Take the largest required segment count and draw that same mesh in each pass. The bounds decrease as the count rises. If the exact bound at the final count is needed, call `curveError` at that count. Keep warnings from every pass and exposure sample.

The choice is independent of evaluation order. Reuse the existing generated mesh cache keyed by shape and segment count. Never store the projection or the pixel budget in the mesh key. The twelve levels of both primitives together use 1,223,376 bytes of vertex and index payload at the current 48-byte vertex stride and 16-bit indices, excluding driver and cache overhead. Close views can require more triangles than the fixed default.

## Bound and assumptions

Work in unit-radius coordinates. Let $n$ be the segment count, $m=\lceil n/2\rceil$, $a=\pi/n$ and $b=\pi/(2m)$. The cylinder's radial gap is $g=1-\cos a$ at every height. The same upper bound applies to the cap fans, scaling inward to zero at each center.

For a sphere, orient the local horizontal $x$ axis along a longitude sector's bisector and take $y$ as vertical. The ideal corners of one latitude band with midpoint polar angle $\theta=(2i+1)b$ lie on the same plane for both triangles, including the nondegenerate triangle at either pole.

$$
x\sin\theta/\cos a + y\cos\theta = \cos b.
$$

The closest plane to the origin maximizes $\sin\theta$. Its normalized chord gap is

$$
g = 1-\frac{\cos b}{\sqrt{1+v^2\tan^2 a}},\qquad
v = \begin{cases}1 & m\text{ odd},\\ \cos b & m\text{ even}.\end{cases}
$$

The native grid uses single-precision vertices. The calculation assumes a maximum normalized displacement $\delta=2\times10^{-6}$ from the ideal grid. Barycentric interpolation preserves that bound on each triangle. The cylinder's axial coordinate is exact. Recheck this assumption with [the native mesh tests](../tests/curve-detail.cpp) after changing generation, float settings or math libraries.

### Off-axis perspective

Let $u$ be a radial vector of length at most one. Use XYZ for a sphere and XZ on a fixed disk of a cylinder. Write the viewport-scaled projection before the constant pixel offset as

$$
P(u)=D\frac{c_{xy}+Bu}{c_w+h^\mathsf{T}u}, \qquad D=\mathrm{diag}(W/2,H/2).
$$

The center $c$ is the transformed origin for the sphere or the transformed disk center at normalized height $t\in[-1,1]$ for the cylinder. The rows of $B$ and $h^\mathsf{T}$ include the local half-size. This formulation permits arbitrary rotation, anisotropic scaling and shear.

Define $A=\max_t\lVert D(c_w B-c_{xy}h^\mathsf{T})\rVert_2$, $J=\lVert DB\rVert_2\lVert h\rVert_2$ and $d=\min_t c_w-\lVert h\rVert_2$. The matrix norm is the largest singular value. The norm of an affine function of height is convex, so checking the two cylinder ends suffices.

Each ideal grid point pairs radially with the smooth surface. Write the stored point as $s u+e$ where $1-g\le s\le1$ and $\lVert e\rVert_2\le\delta$. Cross-multiplying the perspective divides bounds the radial term by $gA$ and the grid perturbation by $\delta(A+J)$. The extra $J$ term comes from the skew product $ue^\mathsf{T}-eu^\mathsf{T}$, whose norm is at most $\delta$. Thus

$$
\lVert P(u)-P(su+e)\rVert_2
\le \frac{(g+\delta)A+\delta J}{d(d-\delta\lVert h\rVert_2)}.
$$

For constant depth on each radial slice, the bound simplifies to $(g+\delta)\lVert DB\rVert_2/\min_t c_w$. The implementation uses double precision and a small roundoff allowance. It tests the padded analytic shape against $z\ge0$, $w-z\ge0$ and $w>0$ first. An ambiguous intersection, including a tangency within the padding, takes the clipping fallback.

The estimate assumes the supplied matrix and the vertex displacement limit. Separate world and shader transformations can lose precision. For instance, binary32 coordinates at 100,000 m are spaced 1/128 m apart. The endpoints of a 1/256 m diameter centered there can round to the same world coordinate. Extra mesh levels cannot recover this detail. Keep tiny objects close to the world origin.
