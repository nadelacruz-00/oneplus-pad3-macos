// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "device.h"
#include "tu_shader.h"
#include "util/blob.h"

namespace adreno {

template <chip CHIP>
static size_t tessellationBytes() { return TU_TESS<CHIP>::BO_SIZE; }

// Turnip makes the tessellation buffer when a pipeline first needs it, with no way to say that it could not.
static bool makeTessellationBuffer(tu_device *tu) {
    mtx_lock(&tu->mutex);
    const bool made = tu->tess_bo || tu_bo_init_new(tu, nullptr, &tu->tess_bo, TU_CALLX(tu, tessellationBytes)(),
                                                    TU_BO_ALLOC_INTERNAL_RESOURCE, "tess") == VK_SUCCESS;
    mtx_unlock(&tu->mutex);
    return made;
}

ShaderCode *loadShader(Device *d, std::span<const uint8_t> code) {
    tu_device *tu = state(d).tu;
    blob_reader blob;
    blob_reader_init(&blob, code.data(), code.size());
    tu_shader *shader = tu_shader_read(tu, nullptr, 0, &blob);
    if (!shader)
        return nullptr;
    auto *loaded = reinterpret_cast<ShaderCode *>(shader);
    if (blob.overrun || blob.current != blob.end || (shader->variant->type == MESA_SHADER_TESS_CTRL && !makeTessellationBuffer(tu))) {
        freeShader(d, loaded);
        return nullptr;
    }
    return loaded;
}

void freeShader(Device *d, ShaderCode *code) { vk_pipeline_cache_object_unref(&state(d).tu->vk, &reinterpret_cast<tu_shader *>(code)->base); }

ShaderLink link(ShaderCode *code) {
    static_assert(sizeof(ShaderLink) == sizeof(tu_pipeline_shader_stage_shader_create_info) &&
                  offsetof(ShaderLink, shader) == offsetof(tu_pipeline_shader_stage_shader_create_info, shader));
    return {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_SHADER_CREATE_INFO_TU, nullptr, code};
}

}  // namespace adreno
