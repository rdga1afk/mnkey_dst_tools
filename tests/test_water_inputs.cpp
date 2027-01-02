// The water program's view direction, sun direction, distance, depth and wave coordinate against the same quantities computed in world space
// (coordinator 8291035862). The material is written for a plane in real size in 0.1 m units under a translation-only node; waterVP / waterFP are the install's.
#include <gtest/gtest.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <cmath>
#include "../game/src/render/water_live_inputs.h"

namespace {

// what waterVP does with these inputs for the vertex that lands on the screen where world point `p` (metres) does
struct Program { glm::dvec3 view, sun; double dist; glm::dvec2 wave, map; double depth; };
Program Vertex(const md::WaterInputs& in, const glm::mat4& vp, const glm::vec3& cam, const glm::vec3& p, const glm::vec3& ground, const glm::vec3& to_sun) {
    const glm::dmat4 wvp(glm::make_mat4(in.wvp)), world(glm::make_mat4(in.world)), inv(glm::make_mat4(in.inv_world));
    glm::dvec4 v = glm::inverse(wvp) * (glm::dmat4(vp) * glm::dvec4(p, 1.0)); v /= v.w;
    const glm::dvec3 ocam = glm::dvec3(in.cam_obj[0], in.cam_obj[1], in.cam_obj[2]) - glm::dvec3(v);
    const glm::dvec3 w = glm::dvec3(world * v);
    const glm::dvec2 base(w.x + in.offset[0], w.z + in.offset[2]);
    Program r;
    r.view = glm::normalize(ocam); r.dist = glm::length(ocam);
    r.sun = glm::normalize(glm::dmat3(inv) * glm::dvec3(to_sun));
    r.wave = base * double(in.scale[0]);
    r.map = (base - glm::dvec2(in.bounds[0], in.bounds[1])) / glm::dvec2(in.bounds[2] - in.bounds[0], in.bounds[3] - in.bounds[1]);
    const double sample = glm::length(glm::dvec3(ground - cam)) / in.depth_far_m;   // the depth map
    r.depth = sample * in.far_clip - r.dist;
    return r;
}

TEST(WaterInputs, ProgramSeesTheWorld) {
    const float water_y = 1.495f, abs_x = 9000.f, abs_z = 20000.f;
    const glm::vec3 cam(10854.9f - abs_x, 363.3f, 21722.9f - abs_z);   // the camera the owner saw the fault from
    const glm::mat4 vp = glm::perspective(glm::radians(60.f), 16.f / 9.f, 1.f, 20000.f) * glm::lookAt(cam, cam + glm::vec3(-0.85f, -0.37f, 0.37f), glm::vec3(0, 1, 0));
    const glm::vec3 to_sun = glm::normalize(glm::vec3(0.6f, 0.35f, -0.4f));
    const md::WaterInputs in = md::BuildWaterInputs(glm::value_ptr(vp), glm::value_ptr(cam), abs_x, abs_z, water_y, 2200.f, 40000.f);
    for (int i = 0; i < 10; ++i) {
        const glm::vec3 p(cam.x - 150.f - 110.f * i, water_y, cam.z + 60.f + 70.f * ((i % 3) - 1));
        const glm::vec3 ground = p + glm::normalize(p - cam) * (2.f + 3.f * i);   // sea bed behind the surface, along the view ray
        const Program r = Vertex(in, vp, cam, p, ground, to_sun);
        const glm::dvec3 view = glm::normalize(glm::dvec3(cam - p));
        const double dist = glm::length(glm::dvec3(cam - p)) * 10.0, depth = glm::length(glm::dvec3(ground - cam)) * 10.0 - dist;
        const glm::dvec2 units((double(abs_x) + p.x) * 10.0, (double(abs_z) + p.z) * 10.0);
        const double span = double(md::kWaterMapBoundsUnits) * 2.0;
        SCOPED_TRACE(i);
        EXPECT_LT(glm::length(r.view - view), 1e-4);
        EXPECT_LT(glm::length(r.sun - glm::dvec3(to_sun)), 1e-4);
        EXPECT_NEAR(r.dist / dist, 1.0, 1e-4);
        EXPECT_NEAR(r.depth, depth, 1e-4 * dist);   // a difference of two distances: the limit is relative to the distance
        EXPECT_LT(glm::length(r.wave - units * 0.004) / glm::length(units * 0.004), 1e-4);
        EXPECT_LT(glm::length(r.map - units / span), 1e-4);
    }
}

}  // namespace
