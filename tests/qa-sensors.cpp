// Independent checks of the public scene, query, runtime and physics APIs.
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace meridian;
constexpr uint32_t high = 1u << 30;
constexpr uint32_t all = 0x7fffffffu;
int checks = 0, failures = 0;
std::string context;

void expect(bool ok, std::string_view message) {
    ++checks;
    if (!ok) {
        std::cerr << "FAIL " << context << ' ' << message << '\n';
        ++failures;
    }
}
bool near(double a, double b, double tolerance = 1e-5) {
    return std::abs(a - b) <= tolerance;
}
bool same(Vec3 a, Vec3 b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
Scene lab(Dimension mode, bool continuous = false) {
    Scene s;
    s.dimension = mode;
    s.physics.gravity = {};
    s.physics.damping = s.physics.angularDamping = 0;
    s.physics.continuous = continuous;
    return s;
}
Entity body(uint32_t id, Body kind, float x, bool sensor = false, uint32_t category = 1,
            uint32_t mask = all) {
    Entity e;
    e.id = id;
    e.body = kind;
    e.position.x = x;
    e.category = category;
    e.mask = mask;
    e.sensor = sensor;
    e.restitution = e.friction = 0;
    return e;
}
bool pair(const Contact& c, uint32_t a, uint32_t b, bool sensor) {
    return c.a == a && c.b == b && c.sensor == sensor && (!sensor || c.normalImpulse == 0);
}
void schema() {
    auto legacy = parseScene(R"({"version":1,"entities":[{"id":1}]})");
    auto& a = legacy.entities.at(0);
    expect(a.category == 1 && a.mask == all && !a.sensor, "legacy defaults");
    a.category = high | 3;
    a.mask = 0;
    a.sensor = true;
    auto restored = parseScene(serializeScene(legacy));
    auto& b = restored.entities.at(0);
    expect(b.category == (high | 3) && b.mask == 0 && b.sensor, "round trip high bits and zero mask");
    for (std::string field :
         {R"("category":0)", R"("category":-1)", R"("category":2147483648)", R"("category":1.5)",
          R"("mask":-1)", R"("mask":2147483648)", R"("mask":false)", R"("sensor":1)"}) {
        bool rejected = false;
        try {
            (void)parseScene(R"({"version":1,"entities":[{"id":1,)" + field + "}]}");
        } catch (const std::exception&) {
            rejected = true;
        }
        expect(rejected, "rejected invalid " + field);
    }
}

void permissions(Dimension mode, bool ccd) {
    // Explicit truth table. Keep expected values independent of collisionAllowed.
    struct Rule {
        uint32_t a, acceptsA, b, acceptsB;
        bool interact;
    };
    constexpr Rule rules[] = {{1, 2, 2, 1, true},           {1, 1, 2, 1, false},
                              {1, 2, 2, 2, false},          {3, 0, 3, all, false},
                              {1, all, 1, 0, false},        {high, high, high, high, true},
                              {high | 1, 6, 2, high, true}, {high | 1, 6, 2, 8, false}};
    for (auto rule : rules) {
        for (bool trigger : {false, true}) {
            auto s = lab(mode, ccd);
            auto mover = body(40, Body::Dynamic, -.875f, false, rule.a, rule.acceptsA);
            mover.velocity.x = 1;
            const auto obstacle = body(7, Body::Static, 0, trigger, rule.b, rule.acceptsB);
            s.entities = {mover, obstacle};
            validate(s);
            Physics p;
            const auto expected = rule.interact ? 1u : 0u;
            expect(p.overlaps(s, 7).size() == expected && p.overlaps(s, 40).size() == expected,
                   "symmetric overlap permissions");
            p.step(s);
            expect(p.contacts.size() == expected && p.contactsFor(s, 40).size() == expected &&
                       p.contactsFor(s, 7).size() == expected,
                   "symmetric tick permissions");
            if (rule.interact && !p.contacts.empty()) {
                const auto& c = p.contacts.front();
                expect(pair(c, 7, 40, trigger) && near(c.normal.x, -1) &&
                           near(c.normalImpulse, trigger ? 0 : 1),
                       "ordered IDs and impulse");
            }
            const bool blocks = rule.interact && !trigger;
            const auto& moved = s.entities[0];
            expect(near(moved.position.x, blocks ? -1 : -.875 + 1. / 120) &&
                       near(moved.velocity.x, blocks ? 0 : 1),
                   "only mutually accepted solids separate");
        }
    }
}

void staticQueries(Dimension mode) {
    auto s = lab(mode);
    s.entities = {body(50, Body::Static, 0, true, 1, 2 | high), body(90, Body::Static, 0, false, high, 1),
                  body(7, Body::Static, .75f, false, 2, 1),     body(5, Body::Static, 0, false, 2, 1),
                  body(6, Body::None, 0, false, 2, 1),          body(8, Body::Static, 0, false, 2, 4),
                  body(9, Body::Static, 0, false, 4, 1)};
    auto& tilted = s.entities[1];
    tilted.rotateBody = true;
    tilted.size = {3, .1f, 2};
    tilted.rotation.z = 45;
    tilted.position.y = .85f;
    s.entities[3].enabled = false;
    auto miss = tilted;
    miss.id = 20;
    miss.position.y = 1.25f; // Bounds overlap but narrow phase must reject this tilted strip.
    s.entities.push_back(miss);
    const auto original = serializeScene(s);
    Physics p;
    const auto both = p.overlaps(s, 50);
    expect(both.size() == 2 && pair(both[0], 7, 50, true) && pair(both[1], 50, 90, true),
           "explicit static overlaps sorted by pair");
    if (both.size() == 2)
        expect(near(both[0].depth, .25) && near(both[0].normal.x, -1) && near(both[0].point.x, .375),
               "overlap penetration, normal and midpoint");
    QueryFilter query;
    query.includeSolids = false;
    expect(p.overlaps(s, 50, query).size() == 2, "sensor subject gives sensor pairs with solids");
    query.mask = high;
    const auto onlyHigh = p.overlaps(s, 50, query);
    expect(onlyHigh.size() == 1 && pair(onlyHigh[0], 50, 90, true), "overlap category filter");
    query.ignore = 90;
    expect(p.overlaps(s, 50, query).empty(), "overlap ignore ID");
    query = {};
    query.category = 4;
    expect(p.overlaps(s, 50, query).empty(), "other entity must accept query category");
    query = {};
    query.includeSensors = false;
    expect(p.overlaps(s, 50, query).empty(), "exclude all sensor pairs");
    expect(p.overlaps(s, 5).empty() && p.overlaps(s, 6).empty() && p.overlaps(s, 999).empty(),
           "inactive and unknown overlap subjects");
    expect(serializeScene(s) == original && p.contacts.empty(), "queries leave scene and history intact");
    p.step(s);
    expect(p.contacts.empty() && p.contactsFor(s, 50).empty(), "no automatic static-static contacts");
    s.entities[2].position.z = 18;
    const auto count = mode == Dimension::Space ? 1u : 2u;
    expect(p.overlaps(s, 50).size() == count, "planar layers ignore visual depth");
}

void filteredRays(Dimension mode) {
    auto s = lab(mode);
    s.entities = {body(1, Body::Static, 1, false, 2, 1),      body(2, Body::None, 1.5f, false, 2, 1),
                  body(3, Body::Static, 2, false, 2, 0),      body(4, Body::Static, 3, false, 2, 8),
                  body(51, Body::Static, 4.5f, true, 2, 1),   body(42, Body::Static, 6.5f, false, high, 1),
                  body(8, Body::Static, 6.5f, false, high, 1)};
    s.entities[0].enabled = false;
    s.entities[4].rotateBody = true;
    s.entities[4].rotation.z = 45;
    s.entities[4].size.y = 3;
    s.entities[6].collider = Collider::Sphere;
    if (mode != Dimension::Space)
        s.entities[4].position.z = 40;
    validate(s);
    Physics p;
    auto nearest = p.raycast(s, {}, {1, 0, 0}, 12);
    expect(nearest && nearest->id == 4 && !nearest->sensor, "default ray excludes inactive and closed masks");
    QueryFilter q;
    q.category = 1;
    q.mask = high | 2;
    auto cast = [&] { return p.raycast(s, {}, {3, 0, 0}, 12, q); };
    auto trigger = cast();
    expect(trigger && trigger->id == 51 && trigger->sensor && near(trigger->distance, 4.5 - std::sqrt(.5)),
           "tilted sensor hit after symmetric ray filtering");
    q.ignore = 51;
    auto farther = cast();
    expect(farther && farther->id == 8 && !farther->sensor && near(farther->distance, 6),
           "ignore near sensor and resolve equal distances by ID");
    q.ignore = 0;
    q.includeSensors = false;
    auto solid = cast();
    expect(solid && solid->id == 8 && !p.raycast(s, {}, {1, 0, 0}, 5.999f, q),
           "solid-only ray and distance cutoff");
    q.includeSolids = false;
    expect(!cast(), "exclude both interaction types");
    q.includeSensors = true;
    q.mask = high;
    expect(!cast(), "sensor-only ray excludes wrong layer");
    q.mask = 2;
    auto match = cast();
    expect(match && match->id == 51, "sensor-only ray uses permitted category");
}

void stationaryEvents(Dimension mode, bool ccd) {
    auto s = lab(mode, ccd);
    s.entities = {body(9, Body::Dynamic, .75f, false, 1, 2), body(2, Body::Static, 0, true, 2, 1)};
    if (mode != Dimension::Space)
        s.entities[0].position.z = -17;
    Runtime run;
    std::vector<ContactEvent> events;
    run.onContact = [&](Scene&, const ContactEvent& e) { events.push_back(e); };
    run.beforeStep = [](Scene& current, const Tick& tick) {
        auto& v = current.entities;
        switch (tick.index) {
        case 1:
            std::reverse(v.begin(), v.end());
            break;
        case 2:
            v[0].mask = 0;
            break;
        case 3:
            v[0].mask = 1;
            break;
        case 4:
            v[0].sensor = false;
            break;
        case 6:
            v[0].sensor = true;
            break;
        case 7:
            v[0].enabled = false;
            break;
        case 8:
            v[0].enabled = true;
            break;
        case 9:
            v.erase(v.begin());
            break;
        }
    };
    run.afterStep = [&](Scene&, const Tick& tick) {
        constexpr std::array<int, 10> counts{1, 1, 0, 1, 0, 0, 1, 0, 1, 0};
        expect(run.sensorCount() == counts.at(tick.index), "stationary trigger count during catch-up");
    };
    expect(run.advance(s, 10. / 120) == 10, "ten fixed ticks in one update");
    using enum ContactPhase;
    struct Event {
        uint64_t tick;
        ContactPhase phase;
        bool sensor;
    };
    constexpr Event expected[] = {{0, Enter, true}, {1, Stay, true},   {2, Exit, true},  {3, Enter, true},
                                  {4, Exit, true},  {4, Enter, false}, {5, Stay, false}, {6, Exit, false},
                                  {6, Enter, true}, {7, Exit, true},   {8, Enter, true}, {9, Exit, true}};
    expect(events.size() == std::size(expected), "stationary trigger event count");
    for (size_t i = 0; i < std::min(events.size(), std::size(expected)); ++i) {
        const auto& actual = events[i];
        const auto& want = expected[i];
        expect(actual.tick == want.tick && actual.phase == want.phase &&
                   pair(actual.contact, 2, 9, want.sensor) && near(actual.contact.normal.x, 1),
               "stable pair, phase, tick and prior type on exit");
    }
    if (events.size() >= 3)
        expect(near(events[2].contact.depth, .25), "exit retains prior geometry");
    expect(run.contactCount() == 0 && run.sensorCount() == 0, "no stale pair after removal");
}

void sensorMotion(Dimension mode, bool ccd) {
    auto s = lab(mode, ccd);
    s.physics.gravity.y = -12;
    s.entities = {body(1, Body::Static, 0), body(2, Body::Dynamic, 0, true)};
    auto& floor = s.entities[0];
    auto& observer = s.entities[1];
    floor.position.y = -.5f;
    floor.size.x = 10;
    floor.friction = observer.friction = 10;
    floor.restitution = observer.restitution = 1;
    observer.position.y = .5f;
    observer.velocity = {1, -1, 0};
    observer.rotateBody = true;
    observer.angularVelocity.z = 60;
    validate(s);
    Physics p;
    bool loadFree = true;
    for (int i = 0; i < 30; ++i) {
        p.step(s);
        loadFree &= p.contacts.size() == 1 && pair(p.contacts.front(), 1, 2, true);
    }
    expect(loadFree, "spinning dynamic sensor never takes a contact impulse");
    constexpr double t = .25, dt = 1. / 120;
    expect(near(observer.position.x, t) && near(observer.position.y, .5 - t - 6 * t * (t + dt)) &&
               near(observer.velocity.x, 1) && near(observer.velocity.y, -4) &&
               near(observer.rotation.z, 15) && near(observer.angularVelocity.z, 60),
           "prescribed free-fall sum and angular travel through a rough floor");
}

void solidInvariance(Dimension mode, bool ccd, bool spinning) {
    auto base = lab(mode, ccd);
    base.physics.gravity.y = -9.81f;
    base.entities = {body(1, Body::Static, 0), body(2, Body::Dynamic, 0), body(3, Body::Dynamic, 0),
                     body(4, Body::Dynamic, -6)};
    base.entities[0].size = {20, 1, 20};
    for (int i = 0; i < 3; ++i)
        base.entities[i].position.y = i - .5f;
    base.entities[2].mass = 3;
    base.entities[3].position.y = 2.5f;
    base.entities[3].velocity = {25, -7.5f, 0};
    base.entities[3].collider = Collider::Sphere;
    for (auto& e : base.entities) {
        e.rotateBody = spinning;
        e.friction = .5f;
    }
    Scene watched = base;
    // A coincident floor must not take pressure. A large spinning sensor and a
    // remote thin fast one must not change solver choice or the time partition.
    auto duplicate = base.entities[0];
    duplicate.id = 5;
    duplicate.sensor = true;
    watched.entities.push_back(duplicate);
    auto giant = body(6, Body::Kinematic, 0, true, 4, 1);
    giant.size = {20000, 20000, 20000};
    giant.rotateBody = true;
    giant.angularVelocity.z = 120000;
    giant.velocity.x = 1200;
    watched.entities.push_back(giant);
    auto remote = body(7, Body::Kinematic, 20000, true, 4, 1);
    remote.size = {.002f, .002f, .002f};
    remote.velocity.x = 3600;
    watched.entities.push_back(remote);
    validate(watched);
    Physics p, q;
    bool unchanged = true, sameBudget = true, noPressure = true;
    for (int i = 0; i < 36; ++i) {
        p.step(base);
        q.step(watched);
        for (size_t k = 0; k < base.entities.size(); ++k) {
            const auto& a = base.entities[k];
            const auto& b = watched.entities[k];
            unchanged &= same(a.position, b.position) && same(a.velocity, b.velocity) &&
                         same(a.rotation, b.rotation) && same(a.angularVelocity, b.angularVelocity);
        }
        sameBudget &= p.stats.substeps == q.stats.substeps && p.stats.sweepEvents == q.stats.sweepEvents &&
                      p.stats.substepLimit == q.stats.substepLimit &&
                      p.stats.sweepLimit == q.stats.sweepLimit;
        for (const auto& c : q.contacts)
            if (c.sensor)
                noPressure &= c.normalImpulse == 0;
        if (i == 0) {
            const auto contacts = q.contactsFor(watched, 2);
            expect(!contacts.empty() && pair(contacts[0], 1, 2, false) &&
                       near(contacts[0].normalImpulse, 4 * 9.81 / 120),
                   "full four-kilogram load at the solid floor");
            expect(std::any_of(contacts.begin(), contacts.end(),
                               [](const Contact& c) { return pair(c, 2, 5, true); }),
                   "coincident sensor detects the resting load");
        }
    }
    expect(unchanged, "adding sensors preserves every solid pose and velocity exactly");
    expect(sameBudget, "adding sensors preserves substeps and solid sweep budget");
    expect(noPressure, "sensors never carry load");
}

enum class Outcome { Stop, Bounce, Ignore };
void sweptPath(Dimension mode, Collider shape, Outcome outcome) {
    auto s = lab(mode, true);
    s.physics.maxSubsteps = 1;
    const bool stop = outcome == Outcome::Stop, bounce = outcome == Outcome::Bounce;
    auto mover = body(80, Body::Dynamic, -4, false, 1, 2 | 4);
    mover.collider = shape;
    mover.velocity.x = 1200;
    mover.size = {.5f, .5f, .5f};
    mover.restitution = bounce ? 1.f : 0.f;
    if (mode != Dimension::Space)
        mover.position.z = 9;
    auto plate = [](uint32_t id, float x, float width = .02f) {
        auto e = body(id, Body::Static, x, true, 4, 1);
        e.size = {width, 6, 6};
        return e;
    };
    auto wall = plate(20, 0, .2f);
    wall.sensor = false;
    wall.category = 2;
    wall.mask = outcome == Outcome::Ignore ? 0 : 1;
    auto denied = plate(40, -3);
    denied.mask = 8;
    // Deliberately place the unreachable sensor before the wall in storage.
    s.entities = {plate(30, 2), mover, plate(10, -2), denied, plate(50, 0, .2f), wall, plate(60, -5)};
    validate(s);
    Runtime run;
    std::vector<ContactEvent> front;
    run.onContact = [&](Scene&, const ContactEvent& e) {
        if (e.contact.a == 10)
            front.push_back(e);
    };
    run.step(s);
    const auto& p = run.physics;
    const auto& result = s.entities[1];
    // Free travel is 10 m. The leading face reaches the wall after 3.65 m.
    // Elastic reflection sends the remaining 6.35 m back toward negative X.
    expect(near(result.position.x, stop     ? -.35
                                   : bounce ? -6.7
                                            : 6) &&
               near(result.velocity.x, stop     ? 0
                                       : bounce ? -1200
                                                : 1200),
           "analytic stop, reflection or pass through excluded wall");
    expect(p.stats.sweepEvents == (stop || bounce ? 1u : 0u) && !p.stats.sweepLimit && p.stats.substeps == 1,
           "only blocking impacts spend CCD budget");
    auto observed = [&](uint32_t id) { return p.contactsFor(s, id); };
    const auto transient = observed(10);
    expect(transient.size() == 1 && pair(transient[0], 10, 80, true) &&
               near(std::abs(transient[0].point.x + 2), .01),
           "one transient contact even after a second crossing");
    expect(observed(30).size() == (stop || bounce ? 0u : 1u), "behind-wall sensor follows physical path");
    expect(observed(60).size() == (bounce ? 1u : 0u), "sensor on reflected path only");
    expect(observed(40).empty(), "denied layer never enters");
    expect(observed(50).size() == 1, "coincident sensor reached at wall time");
    const auto wallHits = observed(20);
    expect(stop || bounce ? wallHits.size() == 1 && pair(wallHits[0], 20, 80, false) &&
                                near(wallHits[0].normalImpulse, bounce ? 2400 : 1200, .001)
                          : wallHits.empty(),
           "physical impulse unaffected by sensor");
    const size_t count = stop ? 2 : 3;
    expect(run.sensorCount() == count && run.contactCount() == count + wallHits.size(),
           "unique contact and sensor counts");
    QueryFilter sensors;
    sensors.includeSolids = false;
    expect(p.contactsFor(s, 80, sensors).size() == count, "filter sensor history");
    sensors.ignore = 10;
    expect(p.contactsFor(s, 80, sensors).size() == count - 1, "ignore a past sensor");
    sensors.mask = 2;
    expect(p.contactsFor(s, 80, sensors).empty(), "filter history by target category");
    expect(p.overlaps(s, 80).size() == (stop ? 2u : 0u), "current overlap differs from sweep history");
    expect(run.advance(s, 1. / 480) == 0 && run.sensorCount() == count, "fractional frame preserves history");
    run.step(s);
    expect(front.size() == 2 && front[0].tick == 0 && front[0].phase == ContactPhase::Enter &&
               front[1].tick == 1 && front[1].phase == ContactPhase::Exit &&
               pair(front[1].contact, 10, 80, true),
           "one enter and next-tick exit for a transient crossing");
    run.reset();
    expect(run.sensorCount() == 0 && p.contactsFor(s, 80).empty(), "reset clears sensor history");
}

void unlimitedObservations(Dimension mode) {
    auto s = lab(mode, true);
    s.physics.maxSubsteps = 1;
    auto probe = body(100, Body::Kinematic, -1, true, 1, 2);
    probe.velocity.x = 12000;
    probe.size = {.2f, .2f, .2f};
    s.entities.push_back(probe);
    for (int i = 0; i < 80; ++i) {
        auto target = body(80 - i, Body::Static, float(i), i % 2 == 0, 2, 1);
        target.size.x = .02f;
        s.entities.push_back(target);
    }
    validate(s);
    Runtime run;
    run.step(s);
    const auto& p = run.physics;
    expect(near(s.entities.front().position.x, 99) && !p.stats.sweepLimit && !p.stats.sweepEvents,
           "eighty observations leave all travel and the impact budget intact");
    bool ordered = p.contacts.size() == 80;
    for (uint32_t i = 0; i < p.contacts.size(); ++i)
        ordered &= pair(p.contacts[i], i + 1, 100, true);
    expect(ordered && run.sensorCount() == 80, "moving sensor sees solids and other sensors in ID order");
    expect(p.overlaps(s, 100).empty(), "probe ends beyond all targets");
}

void crossingSensors(Dimension mode) {
    // Relative speed is 1920 m/s. At first contact the unit center separation
    // has components (0.8, 0.6). Symmetry fixes the contact point at the origin.
    for (float offset : {.3f, .5001f}) {
        auto s = lab(mode, true);
        s.entities = {body(2, Body::Dynamic, 4, true, 2, 1), body(1, Body::Dynamic, -4, true, 1, 2)};
        auto& a = s.entities[1];
        auto& b = s.entities[0];
        a.collider = b.collider = Collider::Sphere;
        a.position.y = -offset;
        b.position.y = offset;
        a.velocity.x = 960;
        b.velocity.x = -960;
        Physics p;
        p.step(s);
        expect(near(a.position.x, 4) && near(b.position.x, -4) && a.velocity.x == 960 &&
                   b.velocity.x == -960 && p.stats.sweepEvents == 0,
               "sensor-only world preserves both trajectories");
        if (offset > .5f) {
            expect(p.contacts.empty(), "moving sensors miss by 0.2 mm");
        } else {
            expect(p.contacts.size() == 1, "opposing sensors cross between samples");
            if (p.contacts.size() == 1) {
                const auto& c = p.contacts[0];
                expect(pair(c, 1, 2, true) && near(c.normal.x, .8) && near(c.normal.y, .6) &&
                           near(c.point.x, 0) && near(c.point.y, 0) && near(c.depth, 0),
                       "oblique sphere sensor geometry at crossing");
            }
        }
    }
}

} // namespace

int main() {
    schema();
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        const std::string dim = mode == Dimension::Flat ? "2D" : mode == Dimension::Layered ? "2.5D" : "3D";
        context = dim;
        staticQueries(mode);
        filteredRays(mode);
        unlimitedObservations(mode);
        crossingSensors(mode);
        for (auto shape : {Collider::Box, Collider::Sphere}) {
            for (auto outcome : {Outcome::Stop, Outcome::Bounce, Outcome::Ignore}) {
                context = dim + (shape == Collider::Box ? " box " : " sphere ") +
                          (outcome == Outcome::Stop     ? "stopped"
                           : outcome == Outcome::Bounce ? "reflected"
                                                        : "free");
                sweptPath(mode, shape, outcome);
            }
        }
        for (bool ccd : {false, true}) {
            context = dim + (ccd ? " continuous" : " discrete");
            permissions(mode, ccd);
            stationaryEvents(mode, ccd);
            sensorMotion(mode, ccd);
            solidInvariance(mode, ccd, false);
            solidInvariance(mode, ccd, true);
        }
    }
    std::cout << checks << " sensor checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
