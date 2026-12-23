// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render: public plugin hook mv_register_render_pass().

#include "render_impl.hpp"
#include <miyov_abi.hpp>
#include "miyov/miyov.h" // mv_render_pass_vtable + hook declarations

#include <algorithm>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace miyov::render {
namespace {

struct RenderPass {
    mv_render_pass_id id = 0;
    std::string name;
    mv_render_pass_vtable vtable{};
};

struct Registry {
    std::mutex mutex;
    std::vector<RenderPass> passes; // kept sorted by (order, id)
    mv_render_pass_id next_id = 1;

    static Registry &instance() {
        static Registry registry;
        return registry;
    }
};

} // namespace

mv_result run_render_passes(mv_canvas *canvas, const mv_irect &damage) {
    std::vector<mv_render_pass_vtable> snapshot;
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        if (reg.passes.empty()) {
            return MV_OK;
        }
        try {
            snapshot.reserve(reg.passes.size());
            for (const RenderPass &p : reg.passes) {
                snapshot.push_back(p.vtable);
            }
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
    }
    for (const mv_render_pass_vtable &vt : snapshot) {
        const mv_result r = vt.execute(vt.userdata, canvas, &damage);
        if (MV_FAILED(r)) {
            return r;
        }
    }
    return MV_OK;
}

} // namespace miyov::render

using miyov::render::Registry;
using miyov::render::RenderPass;

extern "C" {

mv_result mv_register_render_pass(const mv_render_pass_vtable *vtable,
                                  mv_render_pass_id *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    mv_render_pass_vtable given;
    if (!miyov::abi::read(vtable, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    vtable = &given;
    if (vtable->name == nullptr || vtable->name[0] == '\0' || vtable->execute == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!mv_api_version_compatible(vtable->abi_version)) {
        return MV_ERROR_ABI_MISMATCH;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    try {
        RenderPass pass;
        pass.name = vtable->name;
        for (const RenderPass &p : reg.passes) {
            if (p.name == pass.name) {
                return MV_ERROR_ALREADY_EXISTS;
            }
        }
        pass.id = reg.next_id++;
        pass.vtable = *vtable;
        pass.vtable.struct_size = sizeof(mv_render_pass_vtable);
        pass.vtable.name = nullptr; // host owns its own copy in `name`
        const auto pos = std::upper_bound(
            reg.passes.begin(), reg.passes.end(), pass.vtable.order,
            [](int32_t order, const RenderPass &p) { return order < p.vtable.order; });
        const mv_render_pass_id id = pass.id;
        reg.passes.insert(pos, std::move(pass));
        if (out_id != nullptr) {
            *out_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_unregister_render_pass(mv_render_pass_id id) {
    mv_render_pass_vtable removed{};
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.passes.begin(), reg.passes.end(),
                               [id](const RenderPass &p) { return p.id == id; });
        if (it == reg.passes.end()) {
            return MV_ERROR_NOT_FOUND;
        }
        removed = it->vtable;
        reg.passes.erase(it);
    }
    if (removed.destroy != nullptr) {
        removed.destroy(removed.userdata);
    }
    return MV_OK;
}

size_t mv_render_pass_count(void) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    return reg.passes.size();
}

} // extern "C"
