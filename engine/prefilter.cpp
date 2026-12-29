#include "engine/prefilter.hpp"
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace meridian {
namespace {
constexpr double pi = std::numbers::pi;
constexpr int finest = 1024, coarsest = 64;
constexpr double maxLight = std::numeric_limits<float>::max();

struct Direction {
    double x, y, z;
};
Direction direction(int face, double u, double v) {
    const double a = 2 * u - 1, b = 2 * v - 1, k = 1 / std::sqrt(1 + a * a + b * b);
    switch (face) {
    case 0:
        return {k, -b * k, -a * k};
    case 1:
        return {-k, -b * k, a * k};
    case 2:
        return {a * k, k, b * k};
    case 3:
        return {a * k, -k, -b * k};
    case 4:
        return {a * k, -b * k, k};
    default:
        return {-a * k, -b * k, -k};
    }
}
struct Power {
    double r = 0, g = 0, b = 0, area = 0;
    void add(const Power& p, double weight) {
        r += weight * p.r;
        g += weight * p.g;
        b += weight * p.b;
        area += weight * p.area;
    }
    Vec3 average() const {
        if (!(area > 0))
            throw std::runtime_error("Empty GGX filter footprint");
        return {float(std::min(maxLight, r / area)), float(std::min(maxLight, g / area)),
                float(std::min(maxLight, b / area))};
    }
};
// A node stores the integral of radiance against its piecewise-linear hat
// function. The fourth channel carries the integral of the same weight alone.
struct Grid {
    int width, height;
    double step;
    struct Angle {
        double s, c;
    };
    std::vector<Angle> theta, phi;
    std::vector<Power> nodes;
    explicit Grid(int w)
        : width(w), height(w / 2), step(2 * pi / w), theta(height + 1), phi(w), nodes((height + 1) * w) {
        for (int y = 0; y <= height; ++y)
            theta[y] = {y == height ? 0 : std::sin(y * step), std::cos(y * step)};
        for (int x = 0; x < w; ++x)
            phi[x] = {std::sin(x * step - pi), std::cos(x * step - pi)};
    }
    int wrap(int x) const { return x & (width - 1); }
};
struct Span {
    int source, cell;
    double low, high;
};
// Intersect source texels with grid intervals. Integrate linear weights
// exactly over longitude and against sin(theta) over latitude. Every input
// texel contributes, including sources much smaller than a grid cell.
std::vector<Span> spans(int sourceSize, int cells, bool polar) {
    std::vector<Span> result;
    result.reserve(sourceSize + cells);
    const double extent = polar ? pi : 2 * pi;
    const double cellWidth = extent / cells;
    for (int s = 0, i = 0; s < sourceSize && i < cells;) {
        const double a = std::max(extent * s / sourceSize, i * cellWidth);
        const double b = std::min(extent * (s + 1) / sourceSize, (i + 1) * cellWidth);
        const double center = (a + b) * .5, half = (b - a) * .5;
        double area = b - a, moment = 0;
        if (polar) {
            area = 2 * std::sin(center) * std::sin(half);
            moment = 2 * std::cos(center) * (std::sin(half) - half * std::cos(half));
        }
        const double high = std::clamp((area * (center - i * cellWidth) + moment) / cellWidth, 0., area);
        result.push_back({s, i, area - high, high});
        const int sourceEnd = (s + 1) * cells, gridEnd = (i + 1) * sourceSize;
        s += sourceEnd <= gridEnd;
        i += gridEnd <= sourceEnd;
    }
    return result;
}
void project(Grid& grid, const RadianceImage& image) {
    const auto horizontal = spans(image.width, grid.width, false);
    const auto vertical = spans(image.height, grid.height, true);
    std::vector<Power> row(grid.width);
    int previous = -1;
    for (const auto& y : vertical) {
        if (previous != y.source) {
            previous = y.source;
            std::fill(row.begin(), row.end(), Power{});
            auto* pixels = image.pixels.data() + y.source * image.width;
            for (const auto& x : horizontal) {
                const auto p = pixels[x.source];
                if (!(p.x >= 0 && p.y >= 0 && p.z >= 0 && std::isfinite(p.x) && std::isfinite(p.y) &&
                      std::isfinite(p.z)))
                    throw std::invalid_argument("GGX filtering needs finite nonnegative RGB values");
                const Power sample{p.x, p.y, p.z, 1};
                row[x.cell].add(sample, x.low);
                row[grid.wrap(x.cell + 1)].add(sample, x.high);
            }
        }
        auto* north = grid.nodes.data() + y.cell * grid.width;
        auto* south = north + grid.width;
        for (int x = 0; x < grid.width; ++x) {
            north[x].add(row[x], y.low);
            south[x].add(row[x], y.high);
        }
    }
}
void coarsen(const Grid& fine, Grid& coarse) {
    // A coarse hat is a weighted sum of three neighboring fine hats on
    // each axis. The coarse and fine grids represent the same total power.
    for (int y = 0; y <= coarse.height; ++y)
        for (int x = 0; x < coarse.width; ++x) {
            auto& p = coarse.nodes[y * coarse.width + x];
            for (int j = std::max(0, y * 2 - 1); j <= std::min(fine.height, y * 2 + 1); ++j) {
                const auto* row = fine.nodes.data() + j * fine.width;
                const double w = j == y * 2 ? 1 : .5;
                p.add(row[x * 2], w);
                p.add(row[fine.wrap(x * 2 - 1)], .5 * w);
                p.add(row[x * 2 + 1], .5 * w);
            }
        }
}

// Project a source node through every touched cube face. A tent crossing
// an edge or corner contributes to both or all three faces, with unit sum.
void splat(std::vector<Power>& target, Direction d, const Power& sample) {
    constexpr int size = reflectionFaceSize;
    const double axis[] = {d.x, -d.x, d.y, -d.y, d.z, -d.z};
    const double maxAxis = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
    const double u[] = {-d.z, d.z, d.x, d.x, d.x, -d.x};
    const double v[] = {-d.y, -d.y, d.z, -d.z, -d.y, -d.y};
    struct Tap {
        int index;
        double weight;
    };
    std::array<Tap, 12> taps;
    int count = 0;
    double sum = 0;
    for (int face = 0; face < 6; ++face) {
        if (axis[face] * (1 + 1. / size) <= maxAxis)
            continue;
        const double x = (u[face] / axis[face] + 1) * (.5 * size) - .5;
        const double y = (v[face] / axis[face] + 1) * (.5 * size) - .5;
        const int i = int(std::floor(x)), j = int(std::floor(y));
        for (int iy = std::max(0, j); iy <= std::min(size - 1, j + 1); ++iy)
            for (int ix = std::max(0, i); ix <= std::min(size - 1, i + 1); ++ix) {
                const double weight = (1 - std::abs(x - ix)) * (1 - std::abs(y - iy));
                sum += weight;
                taps[count++] = {(face * size + iy) * size + ix, weight};
            }
    }
    for (int i = 0; i < count; ++i)
        target[taps[i].index].add(sample, taps[i].weight / sum);
}
Power mirror(const Grid& grid, ReflectionMip& level) {
    Power total;
    const int pixels = level.size * level.size;
    std::vector<Power> target(6 * pixels);
    for (int y = 0; y <= grid.height; ++y) {
        const auto t = grid.theta[y];
        for (int x = 0; x < grid.width; ++x) {
            const auto p = grid.phi[x];
            const auto& node = grid.nodes[y * grid.width + x];
            total.add(node, 1);
            splat(target, {t.s * p.s, t.c, t.s * p.c}, node);
        }
    }
    for (int f = 0; f < 6; ++f)
        for (int i = 0; i < pixels; ++i)
            level.faces[f][i] = target[f * pixels + i].average();
    return total;
}

// For N = V and t = 1 - N.L, N.H^2 = 1 - t/2. Up to a constant,
// (N.L) D_GGX becomes (1-t) / (1 + b*t)^2. It is convex on [0,1].
// Replacing the narrow peak by a tangent gives a smooth lower bound.
// Integrate that on a coarse grid and its positive residual on finer caps.
struct Tangent {
    double cutoff, value, slope;
    double at(double t) const { return value + slope * (t - cutoff); }
};
struct Band {
    const Grid* grid;
    Tangent outer, inner;
    double radius;
};
struct Kernel {
    double b;
    std::vector<Band> bands;
    Kernel(const std::vector<Grid>& grids, double roughness) {
        const double alpha = roughness * roughness;
        b = (1 - alpha * alpha) / (2 * alpha * alpha);
        Tangent outer{1, 0, 0};
        for (auto it = grids.rbegin(); it != grids.rend(); ++it) {
            const double width = 8 * it->step;
            const double t = b > 0 ? std::max(0., .5 * width * width - 1 / b) : 0;
            const double q = 1 + b * t;
            Tangent inner{t, (1 - t) / (q * q), -(1 + b * (2 - t)) / (q * q * q)};
            bands.push_back({&*it, outer, inner, std::acos(1 - outer.cutoff)});
            if (t == 0)
                break;
            outer = inner;
        }
    }
    // Four quarter-turns about +Y, then the same four directions reflected
    // through the equator. The angular grid supports all eight transforms
    // exactly, so their kernels differ only by a permutation of the nodes.
    std::array<Vec3, 8> sample(Direction n) const {
        const double theta = std::acos(n.y), phi = std::atan2(n.x, n.z) + pi;
        const double horizontal = std::sqrt(n.x * n.x + n.z * n.z);
        std::array<Power, 8> sums{};
        for (const auto& band : bands) {
            const auto& grid = *band.grid;
            const double cosine = 1 - band.outer.cutoff;
            const int first = std::max(0, int(std::floor((theta - band.radius) / grid.step)));
            const int last = std::min(grid.height, int(std::ceil((theta + band.radius) / grid.step)));
            for (int y = first; y <= last; ++y) {
                const auto [s, c] = grid.theta[y];
                const double center = n.y * c, spread = s * horizontal;
                if (center + spread <= cosine)
                    continue;
                int left = 0, length = grid.width;
                if (center - spread < cosine && spread > 0) {
                    const double angle = std::acos(std::clamp((cosine - center) / spread, -1., 1.));
                    left = int(std::floor((phi - angle) / grid.step));
                    length = std::min(grid.width, int(std::ceil((phi + angle) / grid.step)) - left + 1);
                }
                const auto* row = grid.nodes.data() + y * grid.width;
                const auto* flipped = grid.nodes.data() + (grid.height - y) * grid.width;
                const int quarter = grid.width / 4;
                for (int i = 0; i < length; ++i) {
                    const int x = grid.wrap(left + i);
                    const auto p = grid.phi[x];
                    const double t = 1 - center - s * (n.x * p.s + n.z * p.c);
                    if (t >= band.outer.cutoff)
                        continue;
                    const double q = 1 + b * t;
                    const double weight = t < band.inner.cutoff ? band.inner.at(t) : (1 - t) / (q * q);
                    const double tap = std::max(0., weight - band.outer.at(t));
                    for (int turn = 0; turn < 4; ++turn) {
                        const int k = grid.wrap(x + turn * quarter);
                        sums[turn].add(row[k], tap);
                        sums[turn + 4].add(flipped[k], tap);
                    }
                }
            }
        }
        std::array<Vec3, 8> result;
        for (int i = 0; i < 8; ++i)
            result[i] = sums[i].average();
        return result;
    }
};

double areaPrimitive(double x, double y) {
    return std::atan2(x * y, std::sqrt(1 + x * x + y * y));
}
// A normalized zonal convolution preserves the spherical mean. Restore
// that invariant after representing the result by finite cube texels.
void conserve(ReflectionMip& level, const Power& source) {
    Power total;
    const double step = 2. / level.size;
    for (int y = 0; y < level.size; ++y)
        for (int x = 0; x < level.size; ++x) {
            const double a = x * step - 1, b = y * step - 1;
            const double area = areaPrimitive(a + step, b + step) + areaPrimitive(a, b) -
                                areaPrimitive(a, b + step) - areaPrimitive(a + step, b);
            for (const auto& face : level.faces) {
                const auto p = face[y * level.size + x];
                total.add({p.x, p.y, p.z, 1}, area);
            }
        }
    const double scale[] = {total.r > 0 ? source.r / total.r : 1, total.g > 0 ? source.g / total.g : 1,
                            total.b > 0 ? source.b / total.b : 1};
    for (auto& face : level.faces)
        for (auto& p : face)
            for (int k = 0; k < 3; ++k)
                p[k] = float(std::min(maxLight, p[k] * scale[k]));
}

// Gauss-Legendre integration on [0,1], with a cosine change of variable
// to resolve small grazing-angle features near either endpoint.
using Rule = std::array<std::pair<double, double>, 24>;
Rule quadrature() {
    Rule rule;
    constexpr int order = int(std::tuple_size_v<Rule>);
    for (int i = 0; i < order; ++i) {
        double root = std::cos(pi * (i + .75) / (order + .5)), derivative = 0;
        for (int j = 0; j < 10; ++j) {
            double previous = 1, p = root;
            for (int k = 2; k <= order; ++k) {
                const double next = ((2 * k - 1) * root * p - (k - 1) * previous) / k;
                previous = p;
                p = next;
            }
            derivative = order * (previous - root * p) / (1 - root * root);
            const double change = p / derivative;
            root -= change;
            if (std::abs(change) < 1e-15)
                break;
        }
        const double t = .5 * pi * (1 - root);
        rule[i] = {.5 * (1 - std::cos(t)),
                   .5 * pi * std::sin(t) / ((1 - root * root) * derivative * derivative)};
    }
    return rule;
}

// Integrate over half-vector slopes H = normalize(p,q,1), V = (vx,0,nv).
// Positive N.L gives q^2 < (p-low)(high-p). Scaling slopes by alpha keeps
// the GGX peak resolved even in the smoothest and most grazing LUT cells.
std::array<float, 2> integrateDFG(double nv, double roughness, const Rule& rule) {
    const double vx = std::sqrt(1 - nv * nv);
    const double alpha = roughness * roughness, a2 = alpha * alpha;
    const double kv = std::sqrt(a2 + (1 - a2) * nv * nv);
    const double low = -nv / (1 + vx), high = (1 + vx) / nv;
    const double start = std::atan(low / alpha), range = std::atan(high / alpha) - start;
    double a = 0, b = 0;
    for (auto [u, wu] : rule) {
        const double angle = start + u * range;
        const double p = alpha * std::tan(angle);
        const double radius2 = a2 + p * p;
        const double limit = std::atan(std::sqrt((p - low) * (high - p) / radius2));
        const double weight =
            (4 / pi) * wu * range * limit * (nv * std::cos(angle) + alpha * vx * std::sin(angle));
        for (auto [v, wv] : rule) {
            const double theta = v * limit;
            const double s = std::sin(theta), c = std::cos(theta);
            const double nh2 = 1 / (1 + p * p + radius2 * s * s / (c * c));
            const double nl = std::max(0., 2 * (nv + vx * p) * nh2 - nv);
            const double kl = std::sqrt(a2 + (1 - a2) * nl * nl);
            const double visibility = nl / (nv * kl + nl * kv);
            const double f = std::clamp(1 - (nv + vx * p) * std::sqrt(nh2), 0., 1.);
            const double fc = f * f * f * f * f;
            const double contribution = weight * wv * c * c * visibility;
            a += contribution * (1 - fc);
            b += contribution * fc;
        }
    }
    return {float(a), float(b)};
}
} // namespace

Vec3 cubeDirection(int face, float u, float v) {
    if (face < 0 || face >= 6 || !(u >= 0 && u <= 1 && v >= 0 && v <= 1))
        throw std::invalid_argument("Invalid cubemap face or texture coordinates");
    auto d = direction(face, u, v);
    return {float(d.x), float(d.y), float(d.z)};
}

ReflectionCube prefilterGGX(const RadianceImage& image) {
    if (image.width < 1 || image.height < 1 || image.width > 16384 || image.height > 16384 ||
        size_t(image.width) * image.height != image.pixels.size() || image.pixels.size() > (32u << 20))
        throw std::invalid_argument("Invalid GGX panorama dimensions or pixel count");
    ReflectionCube cube;
    for (int mip = 0; mip < reflectionMipCount; ++mip) {
        auto& level = cube[mip];
        level.size = reflectionFaceSize >> mip;
        for (auto& face : level.faces)
            face.resize(level.size * level.size);
    }
    std::vector<Grid> grids;
    grids.emplace_back(finest);
    project(grids.front(), image);
    const auto source = mirror(grids.front(), cube.front());
    conserve(cube.front(), source);
    for (int w = finest / 2; w >= coarsest; w /= 2) {
        grids.emplace_back(w);
        coarsen(grids[grids.size() - 2], grids.back());
    }
    for (int mip = 1; mip < reflectionMipCount; ++mip) {
        auto& level = cube[mip];
        const Kernel kernel(grids, reflectionRoughness(mip));
        // A half-face of +Z covers the four sides. One quadrant of +Y
        // covers both caps, whose image coordinates turn with each rotation.
        constexpr int sides[] = {4, 0, 5, 1};
        const int n = level.size;
        for (int y = 0; y < n / 2; ++y) {
            for (int x = 0; x < n; ++x) {
                auto colors = kernel.sample(direction(4, (x + .5) / n, (y + .5) / n));
                for (int i = 0; i < 4; ++i) {
                    auto& side = level.faces[sides[i]];
                    side[y * n + x] = colors[i];
                    side[(n - 1 - y) * n + x] = colors[i + 4];
                }
            }
            for (int x = 0; x < n / 2; ++x) {
                auto colors = kernel.sample(direction(2, (x + .5) / n, (y + .5) / n));
                int u = x, v = y;
                for (int i = 0; i < 4; ++i) {
                    level.faces[2][v * n + u] = colors[i];
                    level.faces[3][(n - 1 - v) * n + u] = colors[i + 4];
                    std::swap(u, v);
                    v = n - 1 - v;
                }
            }
        }
        conserve(level, source);
    }
    return cube;
}

const DFGTable& ggxDFG() {
    static const DFGTable table = [] {
        DFGTable values;
        const auto rule = quadrature();
        for (int y = 0; y < dfgSize; ++y)
            for (int x = 0; x < dfgSize; ++x)
                values[y * dfgSize + x] = integrateDFG((x + .5) / dfgSize, (y + .5) / dfgSize, rule);
        return values;
    }();
    return table;
}
} // namespace meridian
