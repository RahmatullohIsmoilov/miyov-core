// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-render: public plugin hook vx_register_render_pass().

#include "render_impl.hpp"
#include "vexel/vexel.h" // vx_render_pass_vtable + hook declarations

#include <algorithm>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace vexel::render {
namespace {

struct RenderPass {
    vx_render_pass_id id = 0;
    std::string name;
    vx_render_pass_vtable vtable{};
};

struct Registry {
    std::mutex mutex;
    std::vector<RenderPass> passes; // kept sorted by (order, id)
    vx_render_pass_id next_id = 1;

    static Registry &instance() {
        static Registry registry;
        return registry;
    }
};

} // namespace

vx_result run_render_passes(vx_canvas *canvas, const vx_irect &damage) {
    std::vector<vx_render_pass_vtable> snapshot;
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        if (reg.passes.empty()) {
            return VX_OK;
        }
        try {
            snapshot.reserve(reg.passes.size());
            for (const RenderPass &p : reg.passes) {
                snapshot.push_back(p.vtable);
            }
        } catch (const std::bad_alloc &) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
    }
    for (const vx_render_pass_vtable &vt : snapshot) {
        const vx_result r = vt.execute(vt.userdata, canvas, &damage);
        if (VX_FAILED(r)) {
            return r;
        }
    }
    return VX_OK;
}

} // namespace vexel::render

using vexel::render::Registry;
using vexel::render::RenderPass;

extern "C" {

vx_result vx_register_render_pass(const vx_render_pass_vtable *vtable,
                                  vx_render_pass_id *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    if (vtable == nullptr || vtable->struct_size < sizeof(vx_render_pass_vtable) ||
        vtable->name == nullptr || vtable->name[0] == '\0' || vtable->execute == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!vx_api_version_compatible(vtable->abi_version)) {
        return VX_ERROR_ABI_MISMATCH;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    try {
        RenderPass pass;
        pass.name = vtable->name;
        for (const RenderPass &p : reg.passes) {
            if (p.name == pass.name) {
                return VX_ERROR_ALREADY_EXISTS;
            }
        }
        pass.id = reg.next_id++;
        pass.vtable = *vtable;
        pass.vtable.struct_size = sizeof(vx_render_pass_vtable);
        pass.vtable.name = nullptr; // host owns its own copy in `name`
        const auto pos = std::upper_bound(
            reg.passes.begin(), reg.passes.end(), pass.vtable.order,
            [](int32_t order, const RenderPass &p) { return order < p.vtable.order; });
        const vx_render_pass_id id = pass.id;
        reg.passes.insert(pos, std::move(pass));
        if (out_id != nullptr) {
            *out_id = id;
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_unregister_render_pass(vx_render_pass_id id) {
    vx_render_pass_vtable removed{};
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.passes.begin(), reg.passes.end(),
                               [id](const RenderPass &p) { return p.id == id; });
        if (it == reg.passes.end()) {
            return VX_ERROR_NOT_FOUND;
        }
        removed = it->vtable;
        reg.passes.erase(it);
    }
    if (removed.destroy != nullptr) {
        removed.destroy(removed.userdata);
    }
    return VX_OK;
}

size_t vx_render_pass_count(void) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    return reg.passes.size();
}

} // extern "C"
