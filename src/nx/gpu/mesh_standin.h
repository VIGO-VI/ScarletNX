/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* An Ounce's mesh draws where the device has no VK_EXT_mesh_shader (device.c's mesh_choose): the task program runs as
   a compute program, the mesh program as a compute program that writes its outputs to the record buffer, and a vertex
   program made for the mesh program draws the records (vk/mesh_standin.c).
   The programs keep their ISBE in workgroup memory as they do for the extension, but the task payload is shared
   between two dispatches, so it lives in the scratch buffer, one payload a task workgroup (SNX_VKB_MESHSCRATCH):
   - the task program writes its payload's words at MS_SCRATCH_PAYLOADS + task * payload_words, where
   - the mesh program reads its launcher's payload there: it reads its index in the task's launch from the ISBE as it
     does on the console, which indexes the payload's records as the task program wrote them.
   A task workgroup launches at most MS_GROUP_SLOTS mesh groups (a program counts its lanes' mask, so 32 at most), and
   the stand-in dispatches exactly MS_GROUP_SLOTS mesh workgroups for each task workgroup: the nth of them is the
   task's nth. The scratch buffer's word 0 is the number of triangle corners the mesh programs wrote, which each
   mesh program adds its own to and which the draw reads as its vertex count; words 1 and 2 are the 1 of a dispatch's
   y and z; at MS_SCRATCH_GROUPS one word a task workgroup holds the mesh groups it launched.
   The record buffer holds each corner of each triangle the mesh programs write: 4 words for each slot of the mesh
   program's vertex (shader_mesh_slots), the corner's place in the buffer its record. A corner's slot is the position,
   the per-vertex generics the program writes, then the per-primitive ones (its draw's fragment program reads those
   flat, and a corner carries its triangle's) */
#ifndef SNX_MESH_STANDIN_H
#define SNX_MESH_STANDIN_H
#define MS_GROUP_SLOTS      32u /* the mesh workgroups one task workgroup may launch: a program counts its lanes */
#define MS_GROUPS_MAX       256u /* the task workgroups one draw's scratch has room for */
#define MS_SCRATCH_DISPATCH 0    /* x: the mesh workgroups to launch, y: 1, z: 1 (vkCmdDispatchIndirect) */
#define MS_SCRATCH_DRAW     4    /* vertexCount: the corners written, then instanceCount 1, firstVertex 0, instance 0 */
#define MS_SCRATCH_CAP      3    /* the record buffer's words: a draw's corners stop at its end */
#define MS_SCRATCH_GROUPS   8    /* then the mesh groups each task workgroup launched, MS_GROUPS_MAX of them */
#define MS_SCRATCH_PAYLOADS (MS_SCRATCH_GROUPS + MS_GROUPS_MAX)
#define MS_SLOT_WORDS       4u /* a record's words for each slot */
#define MS_SLOT_POSITION    0xFFu /* a record slot's: the position, not a generic */
#endif
