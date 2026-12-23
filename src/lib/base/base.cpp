// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-base: ABI version queries and error strings.

#include "miyov/base.h"

#include <cstdint>

namespace {

#define MV_STR_IMPL(x) #x
#define MV_STR(x) MV_STR_IMPL(x)

constexpr const char kVersionString[] = MV_STR(MV_API_VERSION_MAJOR_VALUE) "." MV_STR(
    MV_API_VERSION_MINOR_VALUE) "." MV_STR(MV_API_VERSION_PATCH_VALUE);

#undef MV_STR
#undef MV_STR_IMPL

} // namespace

extern "C" {

uint32_t mv_api_version(void) { return MV_API_VERSION; }

const char *mv_api_version_string(void) { return kVersionString; }

bool mv_api_version_compatible(uint32_t header_version) {
    const uint32_t runtime = MV_API_VERSION;
    if (header_version < MV_MAKE_VERSION(0, 1, 0)) {
        return false; // built before the ABI was stable
    }
    return MV_VERSION_MAJOR(header_version) == MV_VERSION_MAJOR(runtime) &&
           MV_VERSION_MINOR(header_version) <= MV_VERSION_MINOR(runtime);
}

const char *mv_result_string(mv_result result) {
    switch (result) {
    case MV_OK:
        return "success";
    case MV_ERROR_UNKNOWN:
        return "unknown error";
    case MV_ERROR_INVALID_ARGUMENT:
        return "invalid argument";
    case MV_ERROR_OUT_OF_MEMORY:
        return "out of memory";
    case MV_ERROR_NOT_IMPLEMENTED:
        return "not implemented";
    case MV_ERROR_UNSUPPORTED:
        return "unsupported";
    case MV_ERROR_PLATFORM:
        return "platform error";
    case MV_ERROR_ABI_MISMATCH:
        return "ABI version mismatch";
    case MV_ERROR_ALREADY_EXISTS:
        return "already exists";
    case MV_ERROR_NOT_FOUND:
        return "not found";
    case MV_ERROR_INVALID_STATE:
        return "invalid state";
    case MV_ERROR_LIMIT_REACHED:
        return "limit reached";
    case MV_ERROR_CANCELLED:
        return "cancelled";
    default:
        return "unrecognized result code";
    }
}

} // extern "C"
