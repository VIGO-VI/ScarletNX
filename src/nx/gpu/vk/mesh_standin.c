/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* An Ounce's mesh draws where the device has no VK_EXT_mesh_shader (device.c's mesh_choose): the programs of the draw
   run as compute programs and write their outputs to the record buffer, and a vertex program made here reads them
   back (mesh_standin.h). The vertex program is the mesh program's own output map (shader_mesh_slots): each slot of the
   record is one of its vertex's outputs, at the location the fragment program reads it (a mesh program's generics are
   their own locations, and the per-primitive ones are flat) */
#include "nx/gpu/vk/vk.h"
#include "nx/runtime/platform/log.h"
#include "nx/gpu/shader/shader.h"
#include "nx/gpu/mesh_standin.h"
#include "common/utilities/spirv_emit.h"
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define MS_PIPE_WAYS 257 /* a prime: a program's pipeline, by the program's address in a table of open addressing */

static struct {
    VkSh* sh;
    VkPipeline pipe;
} g_ms_pipes[MS_PIPE_WAYS];
static VkPipelineLayout g_ms_layouts[32];
static struct {
    VkSh* mesh;
    VkSh* vertex;
} g_ms_vertex[MS_PIPE_WAYS];

/* the vertex program of a mesh program: gl_VertexIndex into the record buffer, each slot of the record to the output
   at its location */
static u32* ms_vertex_spirv(const ShaderInfo* si, size_t* words) {
    SpvEmitter e;
    spv_emit_init(&e, 1024);
    /* the GLSL.std.450 set the corner clamp below reads: without its import the OpExtInst names set id 0, which is not
       SPIR-V (spirv-val: "Id is 0"), and every driver refuses the module (KosmicKrisp: VK_ERROR_UNKNOWN from
       spirv_to_nir, which drops the world's draws) */
    e.glsl = spv_emit_glsl450_import(&e);
    spv_emit_shader_capability(&e);
    u32 f = spv_emit_type_f32(&e), u = spv_emit_type_u32(&e), v4 = spv_emit_type_vec4(&e, f);
    u8 gens[33];
    int n = shader_mesh_slots(si, gens), nvertex = 0;
    u32 out[33] = {0};
    while (nvertex < n && gens[nvertex] != MS_SLOT_POSITION && !(si->prim_mask >> gens[nvertex] & 1)) nvertex++;
    for (int i = 0; i < n; i++) {
        if (gens[i] == MS_SLOT_POSITION) {
            out[i] = spv_emit_interface_variable(&e, SPV_STORAGE_OUTPUT, v4, u, 0, SPV_BUILT_IN_POSITION, 0, 0);
        } else {
            out[i] = spv_emit_interface_variable(&e, SPV_STORAGE_OUTPUT, v4, u, 0, SPV_NOT_BUILTIN, gens[i], 0);
            if (i >= nvertex) spv_emit_flat(&e, out[i]); /* a per-primitive output is not interpolated */
        }
    }
    u32 array = spv_emit_type_runtime_array(&e, u, 4);
    u32 buffer = spv_emit_storage_buffer(&e, spv_emit_type_struct_one(&e, array), (u32)shader_vk_set(ST_MS),
                                         SNX_VKB_MESHREC);
    u32 scratch = spv_emit_storage_buffer(&e, spv_emit_type_struct_one(&e, spv_emit_type_runtime_array(&e, u, 4)),
                                          (u32)shader_vk_set(ST_MS), SNX_VKB_MESHSCRATCH);
    u32 pointer = spv_emit_type_storage_pointer(&e, u);
    u32 zero = spv_emit_constant_u32(&e, u, 0), stride = spv_emit_constant_u32(&e, u, MS_SLOT_WORDS * (u32)n);
    u32 fn = spv_emit_function(&e, 0, spv_emit_type_void(&e), NULL, 0, NULL);
    /* gl_VertexIndex: the corner's place in the record buffer. A draw whose corners ran past the buffer's end reads
       its last record rather than past it (the mesh programs stop writing there: ms_begin's cap) */
    u32 index = spv_emit_builtin_input_u32(&e, u, 42 /* VertexIndex */); /* Input: not e.interface's */
    u32 cap = spv_emit_load(&e, u, spv_emit_storage_access_u32(&e, pointer, scratch, zero,
                                                               spv_emit_constant_u32(&e, u, MS_SCRATCH_CAP)));
    /* the record buffer's last corner: a draw past it repeats that corner rather than reading past the buffer */
    u32 last = spv_emit_binary(&e, SPV_OP_I_SUB, u,
                               spv_emit_binary(&e, SPV_OP_U_DIV, u, cap, stride), spv_emit_constant_u32(&e, u, 1));
    u32 at = spv_emit_glsl_binary(&e, u, e.glsl, SPV_GLSL_U_MIN, spv_emit_load(&e, u, index), last);
    u32 corner = spv_emit_binary(&e, SPV_OP_I_MUL, u, at, stride);
    for (int i = 0; i < n; i++) {
        u32 v[4];
        for (u32 k = 0; k < 4; k++) {
            u32 at = spv_emit_iadd_u32(&e, u, corner, spv_emit_constant_u32(&e, u, MS_SLOT_WORDS * (u32)i + k));
            v[k] = spv_emit_unary(&e, SPV_OP_BITCAST, f,
                                  spv_emit_load(&e, u, spv_emit_storage_access_u32(&e, pointer, buffer, zero, at)));
        }
        spv_emit_store(&e, out[i], spv_emit_vec4_construct(&e, v4, v));
    }
    spv_emit_return(&e);
    spv_emit_function_end(&e);
    {
        u32* list = malloc(((size_t)n + 3) * sizeof *list);
        if (!list) {
            spv_emit_destroy(&e);
            return NULL;
        }
        /* its inputs and outputs, and the two buffers, which spv_emit_interface_variable does not collect */
        list[0] = buffer;
        list[1] = index;
        list[2] = scratch;
        for (int i = 0; i < n; i++) list[3 + i] = out[i];
        spv_emit_entry_str(&e, SPV_STAGE_VERTEX, fn, "main", list, (size_t)n + 3);
        free(list);
    }
    u32* code = spv_emit_finish(&e, words);
    spv_emit_destroy(&e);
    return code;
}

/* The vertex program of a mesh program's stand-in, with its module: made once for each mesh program, NULL when it
   can't be. Its ShaderInfo holds the mesh program's output map, which the fragment program's pipeline links to, and no
   vertex input (draw_key reads sky.in_mask, shader.h) */
VkSh* vk_mesh_standin_vertex(VkSh* mesh) {
    if (!mesh) return NULL;
    u32 h = (u32)(((u64)mesh >> 4) % MS_PIPE_WAYS);
    for (u32 w = 0; w < MS_PIPE_WAYS; w++) {
        u32 k = (h + w) % MS_PIPE_WAYS;
        if (g_ms_vertex[k].mesh == mesh) return g_ms_vertex[k].vertex;
        if (!g_ms_vertex[k].mesh) {
            size_t words = 0;
            u32* spv = ms_vertex_spirv(&mesh->si, &words);
            if (!spv) return NULL;
            VkShaderModule mod = vk_module_spv(spv, words);
            free(spv);
            if (mod == VK_NULL_HANDLE) return NULL;
            VkSh* s = calloc(1, sizeof *s);
            if (!s) return NULL;
            s->stage = ST_VS;
            s->mod = mod;
            s->indexed = mesh->indexed; /* the set's layout is the mesh program's (render.c's draw_key) */
            s->si = mesh->si;           /* the output map and the primitives, not the program's own reads */
            memset(&s->si.tex, 0, sizeof s->si.tex);
            s->si.ntex = 0;
            s->si.cbuf_mask = 0;
            s->si.ngbuf = 0;
            s->si.nimg = 0;
            s->si.in_mask = 0; /* it reads no vertex attribute */
            s->si.out_mask = mesh->si.out_mask;
            s->si.prim_mask = mesh->si.prim_mask;
            s->si.writes_viewport = 0;
            g_ms_vertex[k].mesh = mesh;
            g_ms_vertex[k].vertex = s;
            return s;
        }
    }
    return NULL;
}

/* The stand-in's buffers for a whole frame: one region of the frame's ring, taken when the frame's first stand-in draw
   asks for one, and handed out in slices from there. A draw that took its own slice of the ring waited for it instead
   (vk_stage's reuse waits while another host thread holds vk_lock, and a frame at 4 fps deadlocked there: "the GPU
   thread has waited 14982 ms for vk_lock"), so the region is per frame slot and reset with it */
#define MS_REGION_BYTES (16u << 20)
static struct {
    u32 slot;    /* the frame slot the region belongs to, and vk_frame_slot's of none yet */
    VkBuffer buf;
    u64 off, size, used;
    u8* host;
} g_ms_region;
u8* vk_mesh_standin_region(u64 bytes, u64 align, VkBuffer* buf, u64* off) {
    if (align < 16) align = 16;
    u32 slot = vk_frame_slot();
    if (g_ms_region.slot != slot || !g_ms_region.buf || g_ms_region.used + bytes + align > g_ms_region.size) {
        u64 size = bytes + align > MS_REGION_BYTES ? bytes + align : MS_REGION_BYTES;
        u8* p = vk_stage(size, align, &g_ms_region.buf, &g_ms_region.off);
        if (!p) {
            g_ms_region.buf = VK_NULL_HANDLE;
            g_ms_region.slot = ~0u;
            return NULL;
        }
        g_ms_region.slot = slot;
        g_ms_region.size = size;
        g_ms_region.used = 0;
        g_ms_region.host = p;
    }
    u64 at = (g_ms_region.used + align - 1) & ~(align - 1);
    g_ms_region.used = at + bytes;
    *buf = g_ms_region.buf;
    *off = g_ms_region.off + at;
    return g_ms_region.host + at;
}

/* The pipeline layout of the stand-in's dispatches: the graphics pipeline's sets, and the draw's push constants, which
   a mesh program reads (the depth fix of its position) */
VkPipelineLayout vk_mesh_standin_layout(u32 arrays) {
    arrays &= (1u << 5) - 1;
    if (!g_ms_layouts[arrays]) {
        VkDescriptorSetLayout sets[5];
        for (u32 s = 0; s < g_vk_stage_sets; s++) sets[s] = g_vk_dslayout[(arrays >> s) & 1][s];
        VkPushConstantRange pc = {VK_PUSH_STAGES | VK_SHADER_STAGE_COMPUTE_BIT, 0, 128};
        VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                         .flags = g_vk.has_gpl ? VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT : 0,
                                         .setLayoutCount = g_vk_stage_sets,
                                         .pSetLayouts = sets,
                                         .pushConstantRangeCount = 1,
                                         .pPushConstantRanges = &pc};
        VkPipelineLayout made = VK_NULL_HANDLE;
        if (!VK_OK(vkCreatePipelineLayout(g_vk.dev, &pl, NULL, &made))) return VK_NULL_HANDLE;
        g_ms_layouts[arrays] = made;
    }
    return g_ms_layouts[arrays];
}
/* the compute pipeline of a task or mesh program's stand-in: the program's module, which is a compute program's in the
   stand-in's translation */
VkPipeline vk_mesh_standin_pipeline(VkSh* s) {
    if (!s || s->failed || s->mod == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    u32 h = (u32)(((u64)s >> 4) % MS_PIPE_WAYS);
    for (u32 w = 0; w < MS_PIPE_WAYS; w++) {
        u32 k = (h + w) % MS_PIPE_WAYS;
        if (g_ms_pipes[k].sh == s) return g_ms_pipes[k].pipe;
        if (!g_ms_pipes[k].sh) {
            VkPipelineLayout layout = vk_mesh_standin_layout(s->indexed ? (u32)1 << shader_vk_set(s->stage) : 0);
            VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                              .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                        .module = s->mod,
                                                        .pName = "main"},
                                              .layout = layout};
            VkPipeline made = VK_NULL_HANDLE;
            if (!VK_OK(vkCreateComputePipelines(g_vk.dev, vk_pipeline_cache(), 1, &ci, NULL, &made))) {
                LOG("vulkan: the stand-in of the mesh program at %llx made no compute pipeline\n",
                    (unsigned long long)s->hash);
                return VK_NULL_HANDLE;
            }
            g_ms_pipes[k].sh = s;
            g_ms_pipes[k].pipe = made;
            return made;
        }
    }
    return VK_NULL_HANDLE;
}
