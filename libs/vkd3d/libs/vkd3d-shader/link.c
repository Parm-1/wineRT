/*
 * D3D11 function-linking support.
 *
 * Copyright 2026 the Wine project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include "vkd3d_shader_private.h"

static int dxbc_link_replace_signature(struct vsir_signature *dst,
        const struct vkd3d_shader_signature *src, const unsigned int *interpolation_modes)
{
    struct vsir_signature_element *elements;
    unsigned int i;

    if (src->element_count && !src->elements)
        return VKD3D_ERROR_INVALID_ARGUMENT;

    if (!(elements = vkd3d_calloc(src->element_count, sizeof(*elements))) && src->element_count)
        return VKD3D_ERROR_OUT_OF_MEMORY;

    for (i = 0; i < src->element_count; ++i)
    {
        const struct vkd3d_shader_signature_element *s = &src->elements[i];
        struct vsir_signature_element *d = &elements[i];

        if (!s->semantic_name || !(d->semantic_name = vkd3d_strdup(s->semantic_name)))
            goto fail;
        d->semantic_index = s->semantic_index;
        d->stream_index = s->stream_index;
        d->sysval_semantic = s->sysval_semantic;
        d->component_type = s->component_type;
        d->register_index = s->register_index;
        d->register_count = 1;
        d->mask = s->mask;
        d->used_mask = s->used_mask;
        d->min_precision = s->min_precision;
        d->interpolation_mode = interpolation_modes
                ? interpolation_modes[i] : VKD3DSIM_NONE;
        d->target_location = s->register_index;
    }

    vsir_signature_cleanup(dst);
    dst->elements = elements;
    dst->elements_capacity = src->element_count;
    dst->element_count = src->element_count;
    return VKD3D_OK;

fail:
    while (i--)
        vkd3d_free((void *)elements[i].semantic_name);
    vkd3d_free(elements);
    return VKD3D_ERROR_OUT_OF_MEMORY;
}

static int dxbc_link_remap_operand(struct vsir_operand *operand,
        const struct vkd3d_shader_dxbc_link_info *link_info,
        const struct vkd3d_shader_dxbc_link_function *function,
        unsigned int temp_offset, unsigned int intermediate_temp_base)
{
    const enum vkd3d_shader_dxbc_link_register_type *types = NULL;
    const unsigned int *map;
    unsigned int map_count, i, mapped, source_index;

    for (i = 0; i < operand->idx_count; ++i)
    {
        if (operand->idx[i].rel_addr)
        {
            int ret = dxbc_link_remap_operand(&operand->idx[i].rel_addr->reg,
                    link_info, function, temp_offset, intermediate_temp_base);
            if (ret < 0)
                return ret;
        }
    }

    if (operand->type == VSIR_REGISTER_TEMP)
    {
        if (!operand->idx_count || operand->idx[0].rel_addr)
            return VKD3D_ERROR_INVALID_ARGUMENT;
        if (operand->idx[0].offset > UINT_MAX - temp_offset)
            return VKD3D_ERROR_INVALID_ARGUMENT;
        operand->idx[0].offset += temp_offset;
        return VKD3D_OK;
    }

    if (operand->type == VSIR_REGISTER_INPUT)
    {
        map = function ? function->input_register_map : link_info->input_register_map;
        types = function ? function->input_register_types : NULL;
        map_count = function ? function->input_register_map_count
                : link_info->input_register_map_count;
    }
    else if (operand->type == VSIR_REGISTER_OUTPUT)
    {
        map = function ? function->output_register_map : link_info->output_register_map;
        types = function ? function->output_register_types : NULL;
        map_count = function ? function->output_register_map_count
                : link_info->output_register_map_count;
    }
    else
    {
        return VKD3D_OK;
    }

    source_index = operand->idx_count ? operand->idx[0].offset : 0;
    if (!operand->idx_count || operand->idx[0].rel_addr
            || source_index >= map_count || !map
            || (mapped = map[source_index]) == VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER)
    {
        WARN("Cannot map shader %s register %u.\n",
                operand->type == VSIR_REGISTER_INPUT ? "input" : "output",
                operand->idx_count ? operand->idx[0].offset : 0);
        return VKD3D_ERROR_INVALID_ARGUMENT;
    }

    operand->idx[0].offset = mapped;
    if (types)
    {
        switch (types[source_index])
        {
            case VKD3D_SHADER_DXBC_LINK_REGISTER_INPUT:
                operand->type = VSIR_REGISTER_INPUT;
                break;
            case VKD3D_SHADER_DXBC_LINK_REGISTER_OUTPUT:
                operand->type = VSIR_REGISTER_OUTPUT;
                break;
            case VKD3D_SHADER_DXBC_LINK_REGISTER_TEMP:
                operand->type = VSIR_REGISTER_TEMP;
                if (operand->idx[0].offset > UINT_MAX - intermediate_temp_base)
                    return VKD3D_ERROR_INVALID_ARGUMENT;
                operand->idx[0].offset += intermediate_temp_base;
                break;
            default:
                return VKD3D_ERROR_INVALID_ARGUMENT;
        }
    }
    return VKD3D_OK;
}

static bool dxbc_link_is_io_declaration(enum vkd3d_shader_opcode opcode)
{
    switch (opcode)
    {
        case VSIR_OP_DCL_INPUT:
        case VSIR_OP_DCL_INPUT_SGV:
        case VSIR_OP_DCL_INPUT_SIV:
        case VSIR_OP_DCL_INPUT_PS:
        case VSIR_OP_DCL_INPUT_PS_SGV:
        case VSIR_OP_DCL_INPUT_PS_SIV:
        case VSIR_OP_DCL_OUTPUT:
        case VSIR_OP_DCL_OUTPUT_SGV:
        case VSIR_OP_DCL_OUTPUT_SIV:
            return true;

        default:
            return false;
    }
}

static enum vkd3d_shader_input_sysval_semantic dxbc_link_input_sysval(
        enum vkd3d_shader_sysval_semantic sysval)
{
    switch (sysval)
    {
        case VKD3D_SHADER_SV_POSITION:
            return VKD3D_SIV_POSITION;
        case VKD3D_SHADER_SV_PRIMITIVE_ID:
            return VKD3D_SIV_PRIMITIVE_ID;
        case VKD3D_SHADER_SV_IS_FRONT_FACE:
            return VKD3D_SIV_IS_FRONT_FACE;
        case VKD3D_SHADER_SV_SAMPLE_INDEX:
            return VKD3D_SIV_SAMPLE_INDEX;
        default:
            return VKD3D_SIV_NONE;
    }
}

static void dxbc_link_init_declaration_operand(struct vsir_dst_operand *dst,
        enum vsir_register_type type, const struct vkd3d_shader_signature_element *element)
{
    enum vsir_data_type data_type = VSIR_DATA_F32;

    if (element->component_type == VKD3D_SHADER_COMPONENT_UINT)
        data_type = VSIR_DATA_U32;
    else if (element->component_type == VKD3D_SHADER_COMPONENT_INT)
        data_type = VSIR_DATA_I32;

    vsir_dst_operand_init(dst, type, data_type, 1);
    dst->reg.idx[0].offset = element->register_index;
    dst->write_mask = element->mask;
}

static int dxbc_link_replace_io_declarations(struct vsir_program *program,
        const struct vkd3d_shader_dxbc_link_info *link_info)
{
    struct vkd3d_shader_instruction_array *instructions = &program->instructions;
    const struct vkd3d_shader_signature_element *element;
    struct vkd3d_shader_location location = {0};
    struct vkd3d_shader_instruction *ins;
    unsigned int insertion_idx = instructions->count;
    unsigned int i, count, idx;

    if (instructions->count)
        location = instructions->elements[0].location;

    for (i = 0; i < instructions->count; ++i)
    {
        ins = &instructions->elements[i];
        if (ins->opcode == VSIR_OP_DCL_GLOBAL_FLAGS)
        {
            vkd3d_shader_instruction_make_nop(ins);
            continue;
        }
        if (!dxbc_link_is_io_declaration(ins->opcode))
            continue;
        insertion_idx = min(insertion_idx, i);
        vkd3d_shader_instruction_make_nop(ins);
    }

    if (link_info->input_signature.element_count
            > UINT_MAX - link_info->output_signature.element_count)
        return VKD3D_ERROR_INVALID_ARGUMENT;
    count = link_info->input_signature.element_count + link_info->output_signature.element_count;
    if (!shader_instruction_array_insert_at(instructions, insertion_idx, count))
        return VKD3D_ERROR_OUT_OF_MEMORY;

    idx = insertion_idx;
    for (i = 0; i < link_info->input_signature.element_count; ++i, ++idx)
    {
        enum vkd3d_shader_input_sysval_semantic sysval;
        unsigned int interpolation;

        element = &link_info->input_signature.elements[i];
        ins = &instructions->elements[idx];
        sysval = dxbc_link_input_sysval(element->sysval_semantic);
        interpolation = link_info->input_interpolation_modes
                ? link_info->input_interpolation_modes[i] : VKD3DSIM_LINEAR;
        if (interpolation == VKD3DSIM_NONE)
            interpolation = sysval == VKD3D_SIV_POSITION
                    ? VKD3DSIM_LINEAR_NOPERSPECTIVE : VKD3DSIM_LINEAR;

        if (sysval != VKD3D_SIV_NONE)
        {
            vsir_instruction_init(ins, &location, VSIR_OP_DCL_INPUT_PS_SIV);
            dxbc_link_init_declaration_operand(&ins->declaration.register_semantic.reg,
                    VSIR_REGISTER_INPUT, element);
            ins->declaration.register_semantic.sysval_semantic = sysval;
        }
        else
        {
            vsir_instruction_init(ins, &location, VSIR_OP_DCL_INPUT_PS);
            dxbc_link_init_declaration_operand(&ins->declaration.dst, VSIR_REGISTER_INPUT, element);
        }
        ins->flags = interpolation;
    }

    for (i = 0; i < link_info->output_signature.element_count; ++i, ++idx)
    {
        element = &link_info->output_signature.elements[i];
        ins = &instructions->elements[idx];
        vsir_instruction_init(ins, &location, VSIR_OP_DCL_OUTPUT);
        dxbc_link_init_declaration_operand(&ins->declaration.dst, VSIR_REGISTER_OUTPUT, element);
    }

    return VKD3D_OK;
}

static int dxbc_link_transform_program(struct vsir_program *program,
        const struct vkd3d_shader_dxbc_link_info *link_info)
{
    struct vkd3d_shader_instruction *ins;
    unsigned int i, j;
    int ret;

    if (program->shader_version.type != VKD3D_SHADER_TYPE_LIBRARY
            || link_info->stage != VKD3D_SHADER_DXBC_LINK_STAGE_PIXEL
            || link_info->major_version < 4 || link_info->major_version > 5
            || link_info->minor_version > 1)
        return VKD3D_ERROR_INVALID_ARGUMENT;

    for (i = 0; i < program->instructions.count; ++i)
    {
        ins = &program->instructions.elements[i];
        if (dxbc_link_is_io_declaration(ins->opcode))
            continue;
        for (j = 0; j < ins->dst_count; ++j)
            if ((ret = dxbc_link_remap_operand(&ins->dst[j].reg,
                    link_info, NULL, 0, 0)) < 0)
                return ret;
        for (j = 0; j < ins->src_count; ++j)
            if ((ret = dxbc_link_remap_operand(&ins->src[j].reg,
                    link_info, NULL, 0, 0)) < 0)
                return ret;
        if (ins->predicate && (ret = dxbc_link_remap_operand(
                &((struct vsir_src_operand *)ins->predicate)->reg,
                link_info, NULL, 0, 0)) < 0)
            return ret;
    }

    program->shader_version.type = VKD3D_SHADER_TYPE_PIXEL;
    program->shader_version.major = link_info->major_version;
    program->shader_version.minor = link_info->minor_version;

    if ((ret = dxbc_link_replace_signature(&program->input_signature,
            &link_info->input_signature, link_info->input_interpolation_modes)) < 0)
        return ret;
    if ((ret = dxbc_link_replace_signature(&program->output_signature,
            &link_info->output_signature, NULL)) < 0)
        return ret;
    if ((ret = dxbc_link_replace_io_declarations(program, link_info)) < 0)
        return ret;

    return VKD3D_OK;
}

static bool dxbc_link_is_declaration(enum vkd3d_shader_opcode opcode)
{
    return VSIR_OP_DCL <= opcode && opcode <= VSIR_OP_DCL_VERTICES_OUT;
}

static int dxbc_link_add_temp_declaration(struct vsir_program *program, unsigned int count)
{
    struct vkd3d_shader_instruction_array *instructions = &program->instructions;
    struct vkd3d_shader_location location = {0};
    struct vkd3d_shader_instruction *ins;
    size_t i;

    if (!count)
        return VKD3D_OK;
    if (instructions->count)
        location = instructions->elements[0].location;
    for (i = 0; i < instructions->count; ++i)
        if (!dxbc_link_is_declaration(instructions->elements[i].opcode))
            break;
    if (!shader_instruction_array_insert_at(instructions, i, 1))
        return VKD3D_ERROR_OUT_OF_MEMORY;
    ins = &instructions->elements[i];
    vsir_instruction_init(ins, &location, VSIR_OP_DCL_TEMPS);
    ins->declaration.count = count;
    return VKD3D_OK;
}

static int dxbc_link_add_output_copies(struct vsir_program *program,
        const struct vkd3d_shader_dxbc_link_info *link_info, unsigned int intermediate_temp_base,
        unsigned int intermediate_temp_count)
{
    struct vkd3d_shader_location location = {0};
    struct vkd3d_shader_instruction *ins;
    unsigned int i;

    if (link_info->output_copy_count && !link_info->output_copies)
        return VKD3D_ERROR_INVALID_ARGUMENT;
    if (program->instructions.count)
        location = program->instructions.elements[program->instructions.count - 1].location;

    for (i = 0; i < link_info->output_copy_count; ++i)
    {
        const struct vkd3d_shader_dxbc_link_output_copy *copy = &link_info->output_copies[i];

        if (copy->temporary_register >= intermediate_temp_count
                || !copy->write_mask || copy->write_mask & ~VKD3DSP_WRITEMASK_ALL
                || copy->temporary_register > UINT_MAX - intermediate_temp_base)
            return VKD3D_ERROR_INVALID_ARGUMENT;
        if (!(ins = vsir_program_append(program))
                || !vsir_instruction_init_with_params(program, ins, &location, VSIR_OP_MOV, 1, 1))
            return VKD3D_ERROR_OUT_OF_MEMORY;
        vsir_dst_operand_init(&ins->dst[0], VSIR_REGISTER_OUTPUT, VSIR_DATA_F32, 1);
        ins->dst[0].reg.dimension = VSIR_DIMENSION_VEC4;
        ins->dst[0].reg.idx[0].offset = copy->output_register;
        ins->dst[0].write_mask = copy->write_mask;
        vsir_src_operand_init(&ins->src[0], VSIR_REGISTER_TEMP, VSIR_DATA_F32, 1);
        ins->src[0].reg.dimension = VSIR_DIMENSION_VEC4;
        ins->src[0].reg.idx[0].offset = intermediate_temp_base + copy->temporary_register;
        ins->src[0].swizzle = VKD3D_SHADER_NO_SWIZZLE;
    }
    return VKD3D_OK;
}

static int dxbc_link_transform_function(struct vsir_program *program,
        const struct vkd3d_shader_dxbc_link_info *link_info,
        const struct vkd3d_shader_dxbc_link_function *function,
        unsigned int temp_offset, unsigned int intermediate_temp_base)
{
    struct vkd3d_shader_instruction *ins;
    bool found_return = false;
    unsigned int i, j;
    int ret;

    if (program->shader_version.type != VKD3D_SHADER_TYPE_LIBRARY
            || link_info->stage != VKD3D_SHADER_DXBC_LINK_STAGE_PIXEL
            || link_info->major_version < 4 || link_info->major_version > 5
            || link_info->minor_version > 1)
        return VKD3D_ERROR_INVALID_ARGUMENT;

    for (i = 0; i < program->instructions.count; ++i)
    {
        ins = &program->instructions.elements[i];
        if (ins->opcode == VSIR_OP_RETP || (found_return && ins->opcode != VSIR_OP_NOP))
            return VKD3D_ERROR_NOT_IMPLEMENTED;
        if (ins->opcode == VSIR_OP_RET)
        {
            if (found_return)
                return VKD3D_ERROR_NOT_IMPLEMENTED;
            found_return = true;
            continue;
        }
        if (dxbc_link_is_declaration(ins->opcode))
        {
            if (ins->opcode == VSIR_OP_DCL_INDEXABLE_TEMP)
                return VKD3D_ERROR_NOT_IMPLEMENTED;
            continue;
        }
        for (j = 0; j < ins->dst_count; ++j)
            if ((ret = dxbc_link_remap_operand(&ins->dst[j].reg, link_info,
                    function, temp_offset, intermediate_temp_base)) < 0)
                return ret;
        for (j = 0; j < ins->src_count; ++j)
            if ((ret = dxbc_link_remap_operand(&ins->src[j].reg, link_info,
                    function, temp_offset, intermediate_temp_base)) < 0)
                return ret;
        if (ins->predicate && (ret = dxbc_link_remap_operand(
                &((struct vsir_src_operand *)ins->predicate)->reg, link_info,
                function, temp_offset, intermediate_temp_base)) < 0)
            return ret;
    }

    return found_return ? VKD3D_OK : VKD3D_ERROR_INVALID_ARGUMENT;
}

static int dxbc_link_intermediate_temp_count(
        const struct vkd3d_shader_dxbc_link_info *link_info, unsigned int *count)
{
    unsigned int register_index, i, j;

    *count = 0;

    for (i = 0; i < link_info->function_count; ++i)
    {
        const struct vkd3d_shader_dxbc_link_function *function = &link_info->functions[i];

        for (j = 0; function->input_register_map && function->input_register_types
                && j < function->input_register_map_count; ++j)
            if (function->input_register_map[j] != VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER
                    && function->input_register_types[j] == VKD3D_SHADER_DXBC_LINK_REGISTER_TEMP)
            {
                register_index = function->input_register_map[j];
                if (register_index == UINT_MAX)
                    return VKD3D_ERROR_INVALID_ARGUMENT;
                *count = max(*count, register_index + 1);
            }
        for (j = 0; function->output_register_map && function->output_register_types
                && j < function->output_register_map_count; ++j)
            if (function->output_register_map[j] != VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER
                    && function->output_register_types[j] == VKD3D_SHADER_DXBC_LINK_REGISTER_TEMP)
            {
                register_index = function->output_register_map[j];
                if (register_index == UINT_MAX)
                    return VKD3D_ERROR_INVALID_ARGUMENT;
                *count = max(*count, register_index + 1);
            }
    }
    return VKD3D_OK;
}

static int dxbc_link_merge_programs(struct vsir_program *programs,
        unsigned int program_count, const struct vkd3d_shader_dxbc_link_info *link_info,
        unsigned int total_internal_temps, unsigned int intermediate_temp_count,
        struct vkd3d_shader_message_context *message_context)
{
    struct vkd3d_shader_instruction_array merged = {0};
    struct vsir_program *program = &programs[0];
    struct vkd3d_shader_instruction *ins;
    size_t count = 0, index = 0;
    unsigned int pass, i, j;
    int ret;

    for (i = 0; i < program_count; ++i)
    {
        for (j = 0; j < programs[i].instructions.count; ++j)
        {
            ins = &programs[i].instructions.elements[j];
            if (ins->opcode != VSIR_OP_DCL_TEMPS
                    && ins->opcode != VSIR_OP_DCL_GLOBAL_FLAGS
                    && ins->opcode != VSIR_OP_RET)
            {
                if (count == SIZE_MAX)
                    return VKD3D_ERROR_INVALID_ARGUMENT;
                ++count;
            }
        }
    }
    if (!(merged.elements = vkd3d_calloc(count, sizeof(*merged.elements))) && count)
        return VKD3D_ERROR_OUT_OF_MEMORY;
    merged.capacity = merged.count = count;

    for (pass = 0; pass < 2; ++pass)
    {
        for (i = 0; i < program_count; ++i)
        {
            for (j = 0; j < programs[i].instructions.count; ++j)
            {
                ins = &programs[i].instructions.elements[j];
                if (ins->opcode == VSIR_OP_DCL_TEMPS
                        || ins->opcode == VSIR_OP_DCL_GLOBAL_FLAGS
                        || ins->opcode == VSIR_OP_RET
                        || dxbc_link_is_declaration(ins->opcode) != (pass == 0))
                    continue;
                merged.elements[index++] = *ins;
            }
        }
    }

    shader_instruction_array_cleanup(&program->instructions);
    program->instructions = merged;
    program->shader_version.type = VKD3D_SHADER_TYPE_PIXEL;
    program->shader_version.major = link_info->major_version;
    program->shader_version.minor = link_info->minor_version;
    if (total_internal_temps > UINT_MAX - intermediate_temp_count)
        return VKD3D_ERROR_INVALID_ARGUMENT;
    program->temp_count = total_internal_temps + intermediate_temp_count;

    vsir_descriptor_info_cleanup(&program->descriptors);
    memset(&program->descriptors, 0, sizeof(program->descriptors));
    program->normalisation_flags.has_descriptor_info = false;

    if ((ret = dxbc_link_replace_signature(&program->input_signature,
            &link_info->input_signature, link_info->input_interpolation_modes)) < 0)
        return ret;
    if ((ret = dxbc_link_replace_signature(&program->output_signature,
            &link_info->output_signature, NULL)) < 0)
        return ret;
    if ((ret = dxbc_link_replace_io_declarations(program, link_info)) < 0)
        return ret;
    if ((ret = dxbc_link_add_temp_declaration(program, program->temp_count)) < 0)
        return ret;
    if ((ret = dxbc_link_add_output_copies(program, link_info, total_internal_temps,
            intermediate_temp_count)) < 0)
        return ret;

    return VKD3D_OK;
}

static int dxbc_link_compile_functions(const struct vkd3d_shader_compile_info *compile_info,
        const struct vkd3d_shader_dxbc_link_info *link_info, uint64_t config_flags,
        struct vkd3d_shader_code *out, struct vkd3d_shader_message_context *message_context)
{
    struct vkd3d_shader_code reflection_data = {0};
    struct vkd3d_shader_compile_info function_info;
    struct vsir_program *programs = NULL;
    unsigned int *temp_offsets = NULL;
    unsigned int parsed_count = 0, total_internal_temps = 0;
    unsigned int intermediate_temp_count, i;
    int ret = VKD3D_OK;

    if (!link_info->functions || !link_info->function_count)
        return VKD3D_ERROR_INVALID_ARGUMENT;
    if (!(programs = vkd3d_calloc(link_info->function_count, sizeof(*programs)))
            || !(temp_offsets = vkd3d_calloc(link_info->function_count,
            sizeof(*temp_offsets))))
    {
        ret = VKD3D_ERROR_OUT_OF_MEMORY;
        goto done;
    }

    for (i = 0; i < link_info->function_count; ++i)
    {
        function_info = *compile_info;
        function_info.source = link_info->functions[i].source;
        temp_offsets[i] = total_internal_temps;
        if ((ret = tpf_parse(&function_info, config_flags,
                message_context, &programs[i])) < 0)
            goto done;
        ++parsed_count;
        if (programs[i].temp_count > UINT_MAX - total_internal_temps)
        {
            ret = VKD3D_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        total_internal_temps += programs[i].temp_count;
    }

    if ((ret = dxbc_link_intermediate_temp_count(link_info, &intermediate_temp_count)) < 0)
        goto done;
    for (i = 0; i < link_info->function_count; ++i)
        if ((ret = dxbc_link_transform_function(&programs[i], link_info,
                &link_info->functions[i], temp_offsets[i], total_internal_temps)) < 0)
            goto done;

    if ((ret = dxbc_link_merge_programs(programs, link_info->function_count,
            link_info, total_internal_temps, intermediate_temp_count,
            message_context)) < 0)
        goto done;
    ret = vsir_program_compile(&programs[0], &reflection_data, config_flags,
            compile_info, out, message_context);

done:
    for (i = 0; i < parsed_count; ++i)
        vsir_program_cleanup(&programs[i]);
    vkd3d_shader_free_shader_code(&reflection_data);
    vkd3d_free(temp_offsets);
    vkd3d_free(programs);
    return ret;
}

int vkd3d_shader_link_d3d11(const struct vkd3d_shader_dxbc_link_info *link_info,
        struct vkd3d_shader_code *out, char **messages)
{
    struct vkd3d_shader_message_context message_context;
    struct vkd3d_shader_compile_info compile_info = {0};
    uint64_t config_flags;
    int ret;

    if (messages)
        *messages = NULL;
    if (!link_info || !out || !link_info->functions || !link_info->function_count
            || link_info->stage != VKD3D_SHADER_DXBC_LINK_STAGE_PIXEL
            || link_info->major_version < 4 || link_info->major_version > 5
            || link_info->minor_version > 1)
        return VKD3D_ERROR_INVALID_ARGUMENT;

    memset(out, 0, sizeof(*out));
    compile_info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    compile_info.source = link_info->functions[0].source;
    compile_info.source_type = VKD3D_SHADER_SOURCE_DXBC_TPF;
    compile_info.target_type = VKD3D_SHADER_TARGET_DXBC_TPF;
    compile_info.log_level = VKD3D_SHADER_LOG_WARNING;
    config_flags = vkd3d_shader_init_config_flags();
    vkd3d_shader_message_context_init(&message_context, compile_info.log_level);

    ret = dxbc_link_compile_functions(&compile_info, link_info, config_flags,
            out, &message_context);

    vkd3d_shader_string_from_message_context(messages, &message_context);
    vkd3d_shader_message_context_cleanup(&message_context);
    return ret;
}
