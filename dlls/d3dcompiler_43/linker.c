/*
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
 * Copyright 2026 the Wine project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#define COBJMACROS
#include "wine/debug.h"
#include "d3dcompiler_private.h"

#include <limits.h>

WINE_DEFAULT_DEBUG_CHANNEL(d3dcompiler);

#define TAG_LIBF MAKE_TAG('L', 'I', 'B', 'F')
#define TAG_LIBH MAKE_TAG('L', 'I', 'B', 'H')
#define TAG_LFS0 MAKE_TAG('L', 'F', 'S', '0')

#define MAX_SHADER_BINDINGS 128
#define RETURN_PARAMETER_INDEX (-1)
#define GRAPH_SOURCE_UNBOUND (-1)
#define GRAPH_SOURCE_CALL(index) (-2 - (int)(index))
#define GRAPH_SOURCE_IS_CALL(source) ((source) < GRAPH_SOURCE_UNBOUND)
#define GRAPH_SOURCE_CALL_INDEX(source) ((unsigned int)(-(source) - 2))

static void *realloc_array(void *ptr, size_t count, size_t size)
{
    if (size && count > ~(size_t)0 / size)
        return NULL;
    return realloc(ptr, count * size);
}

struct module_parameter
{
    char *name;
    char *semantic_name;
    D3D_SHADER_VARIABLE_TYPE type;
    D3D_SHADER_VARIABLE_CLASS class;
    UINT rows;
    UINT columns;
    D3D_INTERPOLATION_MODE interpolation;
    D3D_PARAMETER_FLAGS flags;
    UINT first_in_register;
    UINT first_in_component;
    UINT first_out_register;
    UINT first_out_component;
};

struct module_function
{
    char *name;
    void *data;
    SIZE_T size;
    struct module_parameter *parameters;
    unsigned int parameter_count;
    unsigned int input_count;
    unsigned int output_count;
};

struct d3d11_module
{
    ID3D11Module ID3D11Module_iface;
    LONG refcount;
    struct module_function *functions;
    unsigned int function_count;
    bool cbuffers[MAX_SHADER_BINDINGS];
    bool resources[MAX_SHADER_BINDINGS];
    bool samplers[MAX_SHADER_BINDINGS];
    bool uavs[MAX_SHADER_BINDINGS];
};

enum module_instance_kind
{
    MODULE_INSTANCE_LIBRARY,
    MODULE_INSTANCE_GRAPH,
};

struct d3d11_function_linking_graph;

struct d3d11_module_instance
{
    ID3D11ModuleInstance ID3D11ModuleInstance_iface;
    LONG refcount;
    enum module_instance_kind kind;
    char *instance_namespace;
    union
    {
        struct d3d11_module *module;
        struct d3d11_function_linking_graph *graph;
    } u;
};

enum linking_node_type
{
    LINKING_NODE_INPUT,
    LINKING_NODE_OUTPUT,
    LINKING_NODE_CALL,
};

struct graph_parameter
{
    char *name;
    char *semantic_name;
    D3D_SHADER_VARIABLE_TYPE type;
    D3D_SHADER_VARIABLE_CLASS class;
    UINT rows;
    UINT columns;
    D3D_INTERPOLATION_MODE interpolation;
    D3D_PARAMETER_FLAGS flags;
    UINT register_index;
    UINT mask;
    UINT used_mask;
};

struct graph_call
{
    struct d3d11_module *module;
    unsigned int function_index;
    int *input_sources;
    unsigned int input_count;
    int output_destination;
    int output_temporary;
    bool output_used;
};

struct d3d11_function_linking_graph
{
    ID3D11FunctionLinkingGraph ID3D11FunctionLinkingGraph_iface;
    LONG refcount;
    struct graph_parameter *inputs;
    unsigned int input_count;
    struct graph_parameter *outputs;
    unsigned int output_count;
    struct graph_call *calls;
    unsigned int call_count;
    unsigned int intermediate_count;
    bool finalized;
};

struct d3d11_linking_node
{
    ID3D11LinkingNode ID3D11LinkingNode_iface;
    LONG refcount;
    struct d3d11_function_linking_graph *graph;
    enum linking_node_type type;
    unsigned int index;
};

struct d3d11_linker
{
    ID3D11Linker ID3D11Linker_iface;
    LONG refcount;
    struct d3d11_module_instance **libraries;
    unsigned int library_count;
};

static inline struct d3d11_module *impl_from_ID3D11Module(ID3D11Module *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_module, ID3D11Module_iface);
}

static inline struct d3d11_module_instance *impl_from_ID3D11ModuleInstance(ID3D11ModuleInstance *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_module_instance, ID3D11ModuleInstance_iface);
}

static inline struct d3d11_function_linking_graph *impl_from_ID3D11FunctionLinkingGraph(
        ID3D11FunctionLinkingGraph *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_function_linking_graph, ID3D11FunctionLinkingGraph_iface);
}

static inline struct d3d11_linking_node *impl_from_ID3D11LinkingNode(ID3D11LinkingNode *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_linking_node, ID3D11LinkingNode_iface);
}

static inline struct d3d11_linker *impl_from_ID3D11Linker(ID3D11Linker *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_linker, ID3D11Linker_iface);
}

static const struct module_parameter *function_input_parameter(
        const struct module_function *function, unsigned int input_index);
static const struct module_parameter *function_return_parameter(
        const struct module_function *function);

static bool range_valid(size_t offset, size_t count, size_t stride, size_t size)
{
    return offset <= size && count <= (size - offset) / stride;
}

static uint32_t read_link_u32(const void *data)
{
    uint32_t value;
    memcpy(&value, data, sizeof(value));
    return value;
}

static const char *get_string(const void *data, size_t size, size_t offset)
{
    const char *string;

    if (offset >= size)
        return NULL;
    string = (const char *)data + offset;
    return memchr(string, 0, size - offset) ? string : NULL;
}

static int ascii_tolower(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

static int ascii_strcasecmp(const char *a, const char *b)
{
    int ca, cb;

    do
    {
        ca = ascii_tolower((unsigned char)*a++);
        cb = ascii_tolower((unsigned char)*b++);
    } while (ca && ca == cb);
    return ca - cb;
}

static void module_parameter_cleanup(struct module_parameter *parameter)
{
    free(parameter->name);
    free(parameter->semantic_name);
}

static void module_function_cleanup(struct module_function *function)
{
    unsigned int i;

    for (i = 0; i < function->parameter_count; ++i)
        module_parameter_cleanup(&function->parameters[i]);
    free(function->parameters);
    free(function->data);
    free(function->name);
}

static HRESULT parse_library_signature(struct module_function *function,
        const struct vkd3d_shader_code *code)
{
    const size_t parameter_size = 12 * sizeof(uint32_t);
    const unsigned char *data = code->code;
    uint32_t count, header_size;
    unsigned int i, j;

    if (!range_valid(0, 2, sizeof(uint32_t), code->size))
        return E_INVALIDARG;
    count = read_link_u32(data);
    header_size = read_link_u32(data + sizeof(uint32_t));
    if (header_size < 2 * sizeof(uint32_t) || header_size % sizeof(uint32_t)
            || !range_valid(header_size, count, parameter_size, code->size))
        return E_INVALIDARG;

    if (!(function->parameters = calloc(count, sizeof(*function->parameters))) && count)
        return E_OUTOFMEMORY;
    function->parameter_count = count;

    for (i = 0; i < count; ++i)
    {
        const unsigned char *record = data + header_size + i * parameter_size;
        struct module_parameter *parameter = &function->parameters[i];
        const char *name, *semantic;
        uint32_t name_offset = read_link_u32(record);
        uint32_t semantic_offset = read_link_u32(record + 4);

        if (!(name = get_string(data, code->size, name_offset)))
            return E_INVALIDARG;
        if (semantic_offset)
        {
            if (!(semantic = get_string(data, code->size, semantic_offset)))
                return E_INVALIDARG;
        }
        else
        {
            semantic = name;
        }

        if (!(parameter->name = strdup(name)) || !(parameter->semantic_name = strdup(semantic)))
            return E_OUTOFMEMORY;
        parameter->type = read_link_u32(record + 8);
        parameter->class = read_link_u32(record + 12);
        parameter->rows = read_link_u32(record + 16);
        parameter->columns = read_link_u32(record + 20);
        parameter->interpolation = read_link_u32(record + 24);
        parameter->flags = read_link_u32(record + 28);
        parameter->first_in_register = read_link_u32(record + 32);
        parameter->first_in_component = read_link_u32(record + 36);
        parameter->first_out_register = read_link_u32(record + 40);
        parameter->first_out_component = read_link_u32(record + 44);

        if (parameter->type != D3D_SVT_FLOAT || parameter->rows != 1
                || !parameter->columns || parameter->columns > 4
                || (parameter->class != D3D_SVC_SCALAR && parameter->class != D3D_SVC_VECTOR)
                || (parameter->class == D3D_SVC_SCALAR && parameter->columns != 1)
                || parameter->interpolation > D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE
                || (parameter->flags != D3D_PF_IN && parameter->flags != D3D_PF_OUT))
            return E_INVALIDARG;
        if (parameter->flags == D3D_PF_IN)
        {
            if (parameter->first_in_register == UINT_MAX || parameter->first_in_component)
                return E_INVALIDARG;
            ++function->input_count;
        }
        else
        {
            if (parameter->first_out_register == UINT_MAX || parameter->first_out_component)
                return E_INVALIDARG;
            ++function->output_count;
        }
        for (j = 0; j < i; ++j)
        {
            const struct module_parameter *other = &function->parameters[j];

            if (parameter->flags == D3D_PF_IN && other->flags == D3D_PF_IN
                    && parameter->first_in_register == other->first_in_register)
                return E_INVALIDARG;
            if (parameter->flags == D3D_PF_OUT && other->flags == D3D_PF_OUT
                    && parameter->first_out_register == other->first_out_register)
                return E_INVALIDARG;
        }
    }

    return function->output_count == 1 ? S_OK : E_INVALIDARG;
}

static void mark_resource_bindings(struct d3d11_module *module,
        const struct vkd3d_shader_code *code)
{
    const unsigned char *data = code->code;
    uint32_t count, offset, i, j;

    if (!range_valid(0, 4, sizeof(uint32_t), code->size))
        return;
    count = read_link_u32(data + 8);
    offset = read_link_u32(data + 12);
    if (!range_valid(offset, count, 8 * sizeof(uint32_t), code->size))
        return;

    for (i = 0; i < count; ++i)
    {
        const unsigned char *record = data + offset + i * 8 * sizeof(uint32_t);
        uint32_t type = read_link_u32(record + 4);
        uint32_t bind_point = read_link_u32(record + 20);
        uint32_t bind_count = read_link_u32(record + 24);

        if (bind_point >= MAX_SHADER_BINDINGS)
            continue;
        bind_count = min(bind_count, MAX_SHADER_BINDINGS - bind_point);
        for (j = 0; j < bind_count; ++j)
        {
            switch (type)
            {
                case D3D_SIT_CBUFFER:
                case D3D_SIT_TBUFFER:
                    module->cbuffers[bind_point + j] = true;
                    break;
                case D3D_SIT_SAMPLER:
                    module->samplers[bind_point + j] = true;
                    break;
                case D3D_SIT_UAV_RWTYPED:
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_RWBYTEADDRESS:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    module->uavs[bind_point + j] = true;
                    break;
                default:
                    module->resources[bind_point + j] = true;
                    break;
            }
        }
    }
}

static HRESULT parse_function(struct d3d11_module *module, struct module_function *function)
{
    struct vkd3d_shader_code source = {function->data, function->size};
    struct vkd3d_shader_dxbc_desc desc;
    bool have_signature = false;
    unsigned int i;
    HRESULT hr = S_OK;

    if (vkd3d_shader_parse_dxbc(&source, 0, &desc, NULL) < 0)
        return E_INVALIDARG;

    for (i = 0; i < desc.section_count; ++i)
    {
        const struct vkd3d_shader_dxbc_section_desc *section = &desc.sections[i];

        if (section->tag == TAG_LFS0)
        {
            if (have_signature || FAILED(hr = parse_library_signature(function, &section->data)))
                break;
            have_signature = true;
        }
        else if (section->tag == TAG_RDEF)
        {
            mark_resource_bindings(module, &section->data);
        }
    }

    vkd3d_shader_free_dxbc(&desc);
    return FAILED(hr) ? hr : have_signature ? S_OK : E_INVALIDARG;
}

static HRESULT parse_module(struct d3d11_module *module, const void *data, SIZE_T size)
{
    struct vkd3d_shader_code source = {data, size};
    const struct vkd3d_shader_dxbc_section_desc *header = NULL;
    struct vkd3d_shader_dxbc_desc desc;
    unsigned int function_count = 0;
    uint32_t table_offset, header_count;
    unsigned int i, index;
    HRESULT hr = S_OK;

    if (vkd3d_shader_parse_dxbc(&source, 0, &desc, NULL) < 0)
        return E_INVALIDARG;

    for (i = 0; i < desc.section_count; ++i)
    {
        if (desc.sections[i].tag == TAG_LIBF)
            ++function_count;
        else if (desc.sections[i].tag == TAG_LIBH)
        {
            if (header)
            {
                hr = E_INVALIDARG;
                goto done;
            }
            header = &desc.sections[i];
        }
    }
    if (!header || !function_count || !range_valid(0, 5, sizeof(uint32_t), header->data.size))
    {
        hr = E_INVALIDARG;
        goto done;
    }

    header_count = read_link_u32((const unsigned char *)header->data.code + 12);
    table_offset = read_link_u32((const unsigned char *)header->data.code + 16);
    if (read_link_u32(header->data.code) != 1 || header_count != function_count
            || !range_valid(table_offset, function_count, 2 * sizeof(uint32_t), header->data.size))
    {
        hr = E_INVALIDARG;
        goto done;
    }

    if (!(module->functions = calloc(function_count, sizeof(*module->functions))))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    module->function_count = function_count;

    for (i = 0, index = 0; i < desc.section_count; ++i)
    {
        const struct vkd3d_shader_dxbc_section_desc *section = &desc.sections[i];
        const unsigned char *entry;
        const char *name;
        uint32_t name_offset;

        if (section->tag != TAG_LIBF)
            continue;
        entry = (const unsigned char *)header->data.code + table_offset + index * 8;
        name_offset = read_link_u32(entry + 4);
        if (!(name = get_string(header->data.code, header->data.size, name_offset))
                || !(module->functions[index].name = strdup(name))
                || !(module->functions[index].data = malloc(section->data.size)))
        {
            hr = name ? E_OUTOFMEMORY : E_INVALIDARG;
            goto done;
        }
        memcpy(module->functions[index].data, section->data.code, section->data.size);
        module->functions[index].size = section->data.size;
        if (FAILED(hr = parse_function(module, &module->functions[index])))
            goto done;
        ++index;
    }

done:
    vkd3d_shader_free_dxbc(&desc);
    return hr;
}

static HRESULT WINAPI d3d11_module_instance_QueryInterface(ID3D11ModuleInstance *iface,
        REFIID riid, void **object);
static ULONG WINAPI d3d11_module_instance_AddRef(ID3D11ModuleInstance *iface);
static ULONG WINAPI d3d11_module_instance_Release(ID3D11ModuleInstance *iface);

static HRESULT bind_identity_range(struct d3d11_module_instance *instance, const bool *available,
        UINT srcslot, UINT dstslot, UINT count)
{
    unsigned int i;

    if (instance->kind != MODULE_INSTANCE_LIBRARY)
        return E_INVALIDARG;
    if (!count || srcslot >= MAX_SHADER_BINDINGS || dstslot >= MAX_SHADER_BINDINGS
            || count > MAX_SHADER_BINDINGS - srcslot || count > MAX_SHADER_BINDINGS - dstslot)
        return E_FAIL;
    for (i = 0; i < count; ++i)
        if (!available[srcslot + i])
            return S_FALSE;

    /* The linker does not yet remap descriptor declarations. An identity
     * binding is a no-op; accepting any other mapping would report success
     * without changing the linked shader. */
    if (srcslot != dstslot)
        return E_NOTIMPL;
    return S_OK;
}

static HRESULT WINAPI d3d11_module_instance_BindConstantBuffer(ID3D11ModuleInstance *iface,
        UINT srcslot, UINT dstslot, UINT dstoffset)
{
    struct d3d11_module_instance *instance = impl_from_ID3D11ModuleInstance(iface);
    struct d3d11_module *module;

    TRACE("iface %p, srcslot %u, dstslot %u, dstoffset %u.\n", iface, srcslot, dstslot, dstoffset);
    if (dstoffset & 15)
        return E_FAIL;
    if (dstoffset)
        return E_NOTIMPL;
    if (instance->kind != MODULE_INSTANCE_LIBRARY)
        return E_INVALIDARG;
    module = instance->u.module;
    return bind_identity_range(instance, module->cbuffers, srcslot, dstslot, 1);
}

static HRESULT WINAPI d3d11_module_instance_BindConstantBufferByName(ID3D11ModuleInstance *iface,
        const char *name, UINT dstslot, UINT dstoffset)
{
    FIXME("iface %p, name %s, dstslot %u, dstoffset %u not implemented.\n",
            iface, wine_dbgstr_a(name), dstslot, dstoffset);
    return E_NOTIMPL;
}

static HRESULT WINAPI d3d11_module_instance_BindResource(ID3D11ModuleInstance *iface,
        UINT srcslot, UINT dstslot, UINT count)
{
    struct d3d11_module_instance *instance = impl_from_ID3D11ModuleInstance(iface);

    TRACE("iface %p, srcslot %u, dstslot %u, count %u.\n", iface, srcslot, dstslot, count);
    if (instance->kind != MODULE_INSTANCE_LIBRARY)
        return E_INVALIDARG;
    return bind_identity_range(instance, instance->u.module->resources, srcslot, dstslot, count);
}

static HRESULT WINAPI d3d11_module_instance_BindResourceByName(ID3D11ModuleInstance *iface,
        const char *name, UINT dstslot, UINT count)
{
    FIXME("iface %p, name %s, dstslot %u, count %u not implemented.\n",
            iface, wine_dbgstr_a(name), dstslot, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI d3d11_module_instance_BindSampler(ID3D11ModuleInstance *iface,
        UINT srcslot, UINT dstslot, UINT count)
{
    struct d3d11_module_instance *instance = impl_from_ID3D11ModuleInstance(iface);

    TRACE("iface %p, srcslot %u, dstslot %u, count %u.\n", iface, srcslot, dstslot, count);
    if (instance->kind != MODULE_INSTANCE_LIBRARY)
        return E_INVALIDARG;
    return bind_identity_range(instance, instance->u.module->samplers, srcslot, dstslot, count);
}

static HRESULT WINAPI d3d11_module_instance_BindSamplerByName(ID3D11ModuleInstance *iface,
        const char *name, UINT dstslot, UINT count)
{
    FIXME("iface %p, name %s, dstslot %u, count %u not implemented.\n",
            iface, wine_dbgstr_a(name), dstslot, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI d3d11_module_instance_BindUnorderedAccessView(ID3D11ModuleInstance *iface,
        UINT srcslot, UINT dstslot, UINT count)
{
    struct d3d11_module_instance *instance = impl_from_ID3D11ModuleInstance(iface);

    TRACE("iface %p, srcslot %u, dstslot %u, count %u.\n", iface, srcslot, dstslot, count);
    if (instance->kind != MODULE_INSTANCE_LIBRARY)
        return E_INVALIDARG;
    return bind_identity_range(instance, instance->u.module->uavs, srcslot, dstslot, count);
}

static HRESULT WINAPI d3d11_module_instance_BindUnorderedAccessViewByName(ID3D11ModuleInstance *iface,
        const char *name, UINT dstslot, UINT count)
{
    FIXME("iface %p, name %s, dstslot %u, count %u not implemented.\n",
            iface, wine_dbgstr_a(name), dstslot, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI d3d11_module_instance_BindResourceAsUnorderedAccessView(ID3D11ModuleInstance *iface,
        UINT srcslot, UINT dstslot, UINT count)
{
    FIXME("iface %p, srcslot %u, dstslot %u, count %u not implemented.\n",
            iface, srcslot, dstslot, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI d3d11_module_instance_BindResourceAsUnorderedAccessViewByName(
        ID3D11ModuleInstance *iface, const char *name, UINT dstslot, UINT count)
{
    FIXME("iface %p, name %s, dstslot %u, count %u not implemented.\n",
            iface, wine_dbgstr_a(name), dstslot, count);
    return E_NOTIMPL;
}

static const struct ID3D11ModuleInstanceVtbl d3d11_module_instance_vtbl =
{
    d3d11_module_instance_QueryInterface,
    d3d11_module_instance_AddRef,
    d3d11_module_instance_Release,
    d3d11_module_instance_BindConstantBuffer,
    d3d11_module_instance_BindConstantBufferByName,
    d3d11_module_instance_BindResource,
    d3d11_module_instance_BindResourceByName,
    d3d11_module_instance_BindSampler,
    d3d11_module_instance_BindSamplerByName,
    d3d11_module_instance_BindUnorderedAccessView,
    d3d11_module_instance_BindUnorderedAccessViewByName,
    d3d11_module_instance_BindResourceAsUnorderedAccessView,
    d3d11_module_instance_BindResourceAsUnorderedAccessViewByName,
};

static HRESULT WINAPI d3d11_module_instance_QueryInterface(ID3D11ModuleInstance *iface,
        REFIID riid, void **object)
{
    if (!object)
        return E_POINTER;
    if (IsEqualGUID(riid, &IID_ID3D11ModuleInstance) || IsEqualGUID(riid, &IID_IUnknown))
    {
        IUnknown_AddRef((IUnknown *)iface);
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI d3d11_module_instance_AddRef(ID3D11ModuleInstance *iface)
{
    struct d3d11_module_instance *instance = impl_from_ID3D11ModuleInstance(iface);
    return InterlockedIncrement(&instance->refcount);
}

static ULONG WINAPI d3d11_module_instance_Release(ID3D11ModuleInstance *iface)
{
    struct d3d11_module_instance *instance = impl_from_ID3D11ModuleInstance(iface);
    ULONG refcount = InterlockedDecrement(&instance->refcount);

    if (!refcount)
    {
        if (instance->kind == MODULE_INSTANCE_LIBRARY)
            IUnknown_Release((IUnknown *)&instance->u.module->ID3D11Module_iface);
        else
            IUnknown_Release((IUnknown *)&instance->u.graph->ID3D11FunctionLinkingGraph_iface);
        free(instance->instance_namespace);
        free(instance);
    }
    return refcount;
}

static HRESULT create_module_instance(enum module_instance_kind kind, void *parent,
        const char *instance_namespace, ID3D11ModuleInstance **out)
{
    struct d3d11_module_instance *instance;
    if (!out || (kind == MODULE_INSTANCE_LIBRARY && !instance_namespace))
        return E_INVALIDARG;
    *out = NULL;
    if (!(instance = calloc(1, sizeof(*instance))))
        return E_OUTOFMEMORY;
    if (instance_namespace && !(instance->instance_namespace = strdup(instance_namespace)))
    {
        free(instance);
        return E_OUTOFMEMORY;
    }
    instance->ID3D11ModuleInstance_iface.lpVtbl = &d3d11_module_instance_vtbl;
    instance->refcount = 1;
    instance->kind = kind;
    if (kind == MODULE_INSTANCE_LIBRARY)
    {
        instance->u.module = parent;
        IUnknown_AddRef((IUnknown *)&instance->u.module->ID3D11Module_iface);
    }
    else
    {
        instance->u.graph = parent;
        IUnknown_AddRef((IUnknown *)&instance->u.graph->ID3D11FunctionLinkingGraph_iface);
    }
    *out = &instance->ID3D11ModuleInstance_iface;
    return S_OK;
}

static HRESULT WINAPI d3d11_module_QueryInterface(ID3D11Module *iface, REFIID riid, void **object)
{
    if (!object)
        return E_POINTER;
    if (IsEqualGUID(riid, &IID_ID3D11Module) || IsEqualGUID(riid, &IID_IUnknown))
    {
        IUnknown_AddRef((IUnknown *)iface);
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI d3d11_module_AddRef(ID3D11Module *iface)
{
    struct d3d11_module *module = impl_from_ID3D11Module(iface);
    return InterlockedIncrement(&module->refcount);
}

static ULONG WINAPI d3d11_module_Release(ID3D11Module *iface)
{
    struct d3d11_module *module = impl_from_ID3D11Module(iface);
    ULONG refcount = InterlockedDecrement(&module->refcount);
    unsigned int i;

    if (!refcount)
    {
        for (i = 0; i < module->function_count; ++i)
            module_function_cleanup(&module->functions[i]);
        free(module->functions);
        free(module);
    }
    return refcount;
}

static HRESULT WINAPI d3d11_module_CreateInstance(ID3D11Module *iface,
        const char *instance_namespace, ID3D11ModuleInstance **instance)
{
    return create_module_instance(MODULE_INSTANCE_LIBRARY, impl_from_ID3D11Module(iface),
            instance_namespace, instance);
}

static const struct ID3D11ModuleVtbl d3d11_module_vtbl =
{
    d3d11_module_QueryInterface,
    d3d11_module_AddRef,
    d3d11_module_Release,
    d3d11_module_CreateInstance,
};

HRESULT d3d11_module_create(const void *data, SIZE_T size, ID3D11Module **module)
{
    struct d3d11_module *object;
    HRESULT hr;

    if (!data || !size || !module)
        return E_INVALIDARG;
    *module = NULL;
    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;
    object->ID3D11Module_iface.lpVtbl = &d3d11_module_vtbl;
    object->refcount = 1;
    if (FAILED(hr = parse_module(object, data, size)))
    {
        IUnknown_Release((IUnknown *)&object->ID3D11Module_iface);
        return hr;
    }
    *module = &object->ID3D11Module_iface;
    return S_OK;
}

static HRESULT WINAPI d3d11_linking_node_QueryInterface(ID3D11LinkingNode *iface,
        REFIID riid, void **object)
{
    if (!object)
        return E_POINTER;
    if (IsEqualGUID(riid, &IID_ID3D11LinkingNode) || IsEqualGUID(riid, &IID_IUnknown))
    {
        IUnknown_AddRef((IUnknown *)iface);
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI d3d11_linking_node_AddRef(ID3D11LinkingNode *iface)
{
    return InterlockedIncrement(&impl_from_ID3D11LinkingNode(iface)->refcount);
}

static ULONG WINAPI d3d11_linking_node_Release(ID3D11LinkingNode *iface)
{
    struct d3d11_linking_node *node = impl_from_ID3D11LinkingNode(iface);
    ULONG refcount = InterlockedDecrement(&node->refcount);

    if (!refcount)
    {
        IUnknown_Release((IUnknown *)&node->graph->ID3D11FunctionLinkingGraph_iface);
        free(node);
    }
    return refcount;
}

static const struct ID3D11LinkingNodeVtbl d3d11_linking_node_vtbl =
{
    d3d11_linking_node_QueryInterface,
    d3d11_linking_node_AddRef,
    d3d11_linking_node_Release,
};

static HRESULT create_linking_node(struct d3d11_function_linking_graph *graph,
        enum linking_node_type type, unsigned int index, ID3D11LinkingNode **out)
{
    struct d3d11_linking_node *node;

    if (!out)
        return E_INVALIDARG;
    *out = NULL;
    if (!(node = calloc(1, sizeof(*node))))
        return E_OUTOFMEMORY;
    node->ID3D11LinkingNode_iface.lpVtbl = &d3d11_linking_node_vtbl;
    node->refcount = 1;
    node->graph = graph;
    node->type = type;
    node->index = index;
    IUnknown_AddRef((IUnknown *)&graph->ID3D11FunctionLinkingGraph_iface);
    *out = &node->ID3D11LinkingNode_iface;
    return S_OK;
}

static void graph_parameter_cleanup(struct graph_parameter *parameter)
{
    free(parameter->name);
    free(parameter->semantic_name);
}

static HRESULT copy_graph_parameters(const D3D11_PARAMETER_DESC *descs, UINT count,
        D3D_PARAMETER_FLAGS required_flag, struct graph_parameter **out)
{
    struct graph_parameter *parameters;
    unsigned int i;

    if (!descs || !count || !out)
        return E_INVALIDARG;
    if (!(parameters = calloc(count, sizeof(*parameters))))
        return E_OUTOFMEMORY;

    for (i = 0; i < count; ++i)
    {
        const D3D11_PARAMETER_DESC *src = &descs[i];
        struct graph_parameter *dst = &parameters[i];

        if (!src->Name || !src->SemanticName || src->Type != D3D_SVT_FLOAT
                || (src->Class != D3D_SVC_SCALAR && src->Class != D3D_SVC_VECTOR)
                || src->Rows != 1 || !src->Columns || src->Columns > 4
                || (src->Class == D3D_SVC_SCALAR && src->Columns != 1)
                || src->InterpolationMode > D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE
                || src->Flags != required_flag)
            goto invalid;
        if (!(dst->name = strdup(src->Name)) || !(dst->semantic_name = strdup(src->SemanticName)))
            goto oom;
        dst->type = src->Type;
        dst->class = src->Class;
        dst->rows = src->Rows;
        dst->columns = src->Columns;
        dst->interpolation = src->InterpolationMode;
        dst->flags = src->Flags;
        dst->register_index = i;
        dst->mask = (1u << src->Columns) - 1;
    }
    *out = parameters;
    return S_OK;

invalid:
    while (i--)
        graph_parameter_cleanup(&parameters[i]);
    free(parameters);
    return E_INVALIDARG;
oom:
    graph_parameter_cleanup(&parameters[i]);
    while (i--)
        graph_parameter_cleanup(&parameters[i]);
    free(parameters);
    return E_OUTOFMEMORY;
}

static HRESULT WINAPI d3d11_function_linking_graph_QueryInterface(ID3D11FunctionLinkingGraph *iface,
        REFIID riid, void **object)
{
    if (!object)
        return E_POINTER;
    if (IsEqualGUID(riid, &IID_ID3D11FunctionLinkingGraph) || IsEqualGUID(riid, &IID_IUnknown))
    {
        IUnknown_AddRef((IUnknown *)iface);
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI d3d11_function_linking_graph_AddRef(ID3D11FunctionLinkingGraph *iface)
{
    return InterlockedIncrement(&impl_from_ID3D11FunctionLinkingGraph(iface)->refcount);
}

static ULONG WINAPI d3d11_function_linking_graph_Release(ID3D11FunctionLinkingGraph *iface)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    ULONG refcount = InterlockedDecrement(&graph->refcount);
    unsigned int i;

    if (!refcount)
    {
        for (i = 0; i < graph->input_count; ++i)
            graph_parameter_cleanup(&graph->inputs[i]);
        for (i = 0; i < graph->output_count; ++i)
            graph_parameter_cleanup(&graph->outputs[i]);
        for (i = 0; i < graph->call_count; ++i)
        {
            IUnknown_Release((IUnknown *)&graph->calls[i].module->ID3D11Module_iface);
            free(graph->calls[i].input_sources);
        }
        free(graph->inputs);
        free(graph->outputs);
        free(graph->calls);
        free(graph);
    }
    return refcount;
}

static HRESULT WINAPI d3d11_function_linking_graph_CreateModuleInstance(
        ID3D11FunctionLinkingGraph *iface, ID3D11ModuleInstance **instance, ID3DBlob **error)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    unsigned int i, j;
    HRESULT hr;

    if (error)
        *error = NULL;
    if (!instance)
        return E_INVALIDARG;
    *instance = NULL;
    if (graph->finalized || !graph->inputs || !graph->outputs || !graph->call_count)
        return E_INVALIDARG;
    for (i = 0; i < graph->call_count; ++i)
    {
        for (j = 0; j < graph->calls[i].input_count; ++j)
            if (graph->calls[i].input_sources[j] == GRAPH_SOURCE_UNBOUND)
                return E_FAIL;
        if (!graph->calls[i].output_used)
            return E_FAIL;
    }
    if (FAILED(hr = create_module_instance(MODULE_INSTANCE_GRAPH, graph, NULL, instance)))
        return hr;
    graph->finalized = true;
    return S_OK;
}

static HRESULT WINAPI d3d11_function_linking_graph_SetInputSignature(ID3D11FunctionLinkingGraph *iface,
        const D3D11_PARAMETER_DESC *parameter_desc, UINT parameter_count, ID3D11LinkingNode **input_node)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    unsigned int i;
    HRESULT hr;

    TRACE("iface %p, parameter_desc %p, parameter_count %u, input_node %p.\n",
            iface, parameter_desc, parameter_count, input_node);
    for (i = 0; parameter_desc && i < parameter_count; ++i)
        TRACE("input[%u] name %s, semantic %s, type %u, class %u, rows %u, columns %u, "
                "interpolation %u, flags %#x, in r%u.%u, out r%u.%u.\n", i,
                debugstr_a(parameter_desc[i].Name), debugstr_a(parameter_desc[i].SemanticName),
                parameter_desc[i].Type, parameter_desc[i].Class, parameter_desc[i].Rows,
                parameter_desc[i].Columns, parameter_desc[i].InterpolationMode,
                parameter_desc[i].Flags, parameter_desc[i].FirstInRegister,
                parameter_desc[i].FirstInComponent, parameter_desc[i].FirstOutRegister,
                parameter_desc[i].FirstOutComponent);
    if (!input_node)
        return E_INVALIDARG;
    *input_node = NULL;
    if (graph->finalized || graph->inputs)
        return E_INVALIDARG;
    if (FAILED(hr = copy_graph_parameters(parameter_desc, parameter_count, D3D_PF_IN, &graph->inputs)))
        return hr;
    graph->input_count = parameter_count;
    if (FAILED(hr = create_linking_node(graph, LINKING_NODE_INPUT, 0, input_node)))
    {
        while (graph->input_count)
            graph_parameter_cleanup(&graph->inputs[--graph->input_count]);
        free(graph->inputs);
        graph->inputs = NULL;
    }
    return hr;
}

static HRESULT WINAPI d3d11_function_linking_graph_SetOutputSignature(ID3D11FunctionLinkingGraph *iface,
        const D3D11_PARAMETER_DESC *parameter_desc, UINT parameter_count, ID3D11LinkingNode **output_node)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    unsigned int i;
    HRESULT hr;

    TRACE("iface %p, parameter_desc %p, parameter_count %u, output_node %p.\n",
            iface, parameter_desc, parameter_count, output_node);
    for (i = 0; parameter_desc && i < parameter_count; ++i)
        TRACE("output[%u] name %s, semantic %s, type %u, class %u, rows %u, columns %u, "
                "interpolation %u, flags %#x, in r%u.%u, out r%u.%u.\n", i,
                debugstr_a(parameter_desc[i].Name), debugstr_a(parameter_desc[i].SemanticName),
                parameter_desc[i].Type, parameter_desc[i].Class, parameter_desc[i].Rows,
                parameter_desc[i].Columns, parameter_desc[i].InterpolationMode,
                parameter_desc[i].Flags, parameter_desc[i].FirstInRegister,
                parameter_desc[i].FirstInComponent, parameter_desc[i].FirstOutRegister,
                parameter_desc[i].FirstOutComponent);
    if (!output_node)
        return E_INVALIDARG;
    *output_node = NULL;
    if (graph->finalized || graph->outputs)
        return E_INVALIDARG;
    if (FAILED(hr = copy_graph_parameters(parameter_desc, parameter_count, D3D_PF_OUT, &graph->outputs)))
        return hr;
    graph->output_count = parameter_count;
    if (FAILED(hr = create_linking_node(graph, LINKING_NODE_OUTPUT, 0, output_node)))
    {
        while (graph->output_count)
            graph_parameter_cleanup(&graph->outputs[--graph->output_count]);
        free(graph->outputs);
        graph->outputs = NULL;
    }
    return hr;
}

static int find_module_function(const struct d3d11_module *module, const char *name)
{
    unsigned int i;
    for (i = 0; i < module->function_count; ++i)
        if (!strcmp(module->functions[i].name, name))
            return i;
    return -1;
}

static HRESULT WINAPI d3d11_function_linking_graph_CallFunction(ID3D11FunctionLinkingGraph *iface,
        const char *namespace, ID3D11Module *module_iface, const char *function_name,
        ID3D11LinkingNode **call_node)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    struct d3d11_module *module;
    struct graph_call *calls, *call;
    int function_index;
    unsigned int i;
    HRESULT hr;

    if (!call_node)
        return E_INVALIDARG;
    *call_node = NULL;
    if (graph->finalized || (namespace && namespace[0]) || !module_iface || !function_name
            || module_iface->lpVtbl != &d3d11_module_vtbl)
        return E_INVALIDARG;
    module = impl_from_ID3D11Module(module_iface);
    if ((function_index = find_module_function(module, function_name)) < 0)
        return E_FAIL;
    TRACE("iface %p, namespace %s, module %p, function %s, index %d, parameters %u, "
            "inputs %u, outputs %u, call_node %p.\n", iface, debugstr_a(namespace),
            module_iface, debugstr_a(function_name), function_index,
            module->functions[function_index].parameter_count,
            module->functions[function_index].input_count,
            module->functions[function_index].output_count, call_node);
    for (i = 0; i < module->functions[function_index].parameter_count; ++i)
    {
        const struct module_parameter *p = &module->functions[function_index].parameters[i];
        TRACE("function parameter[%u] name %s, semantic %s, type %u, class %u, rows %u, "
                "columns %u, interpolation %u, flags %#x, in r%u.%u, out r%u.%u.\n", i,
                debugstr_a(p->name), debugstr_a(p->semantic_name), p->type, p->class,
                p->rows, p->columns, p->interpolation, p->flags, p->first_in_register,
                p->first_in_component, p->first_out_register, p->first_out_component);
    }
    if (graph->call_count == UINT_MAX
            || !(calls = realloc_array(graph->calls, graph->call_count + 1, sizeof(*calls))))
        return E_OUTOFMEMORY;
    graph->calls = calls;
    call = &graph->calls[graph->call_count];
    memset(call, 0, sizeof(*call));
    call->module = module;
    call->function_index = function_index;
    call->input_count = module->functions[function_index].input_count;
    call->output_destination = -1;
    call->output_temporary = -1;
    if (!(call->input_sources = calloc(call->input_count,
            sizeof(*call->input_sources))) && call->input_count)
        return E_OUTOFMEMORY;
    for (i = 0; i < call->input_count; ++i)
        call->input_sources[i] = GRAPH_SOURCE_UNBOUND;
    IUnknown_AddRef((IUnknown *)module_iface);
    if (FAILED(hr = create_linking_node(graph, LINKING_NODE_CALL, graph->call_count, call_node)))
    {
        IUnknown_Release((IUnknown *)module_iface);
        free(call->input_sources);
        memset(call, 0, sizeof(*call));
        return hr;
    }
    ++graph->call_count;
    return S_OK;
}

static bool module_parameters_compatible(const struct module_parameter *src,
        const struct module_parameter *dst)
{
    return src && dst && src->type == dst->type && src->class == dst->class
            && src->rows == dst->rows && src->columns == dst->columns;
}

static bool graph_module_parameters_compatible(const struct graph_parameter *graph_parameter,
        const struct module_parameter *module_parameter)
{
    return graph_parameter && module_parameter
            && graph_parameter->type == module_parameter->type
            && graph_parameter->class == module_parameter->class
            && graph_parameter->rows == module_parameter->rows
            && graph_parameter->columns == module_parameter->columns;
}

static HRESULT WINAPI d3d11_function_linking_graph_PassValue(ID3D11FunctionLinkingGraph *iface,
        ID3D11LinkingNode *src_iface, INT src_parameter_index, ID3D11LinkingNode *dst_iface,
        INT dst_parameter_index)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    struct d3d11_linking_node *src, *dst;
    struct graph_call *call;

    TRACE("iface %p, src_node %p, src_parameter_index %d, dst_node %p, "
            "dst_parameter_index %d.\n", iface, src_iface, src_parameter_index,
            dst_iface, dst_parameter_index);
    if (graph->finalized || !src_iface || !dst_iface
            || src_iface->lpVtbl != &d3d11_linking_node_vtbl
            || dst_iface->lpVtbl != &d3d11_linking_node_vtbl)
        return E_INVALIDARG;
    src = impl_from_ID3D11LinkingNode(src_iface);
    dst = impl_from_ID3D11LinkingNode(dst_iface);
    if (src->graph != graph || dst->graph != graph)
        return E_INVALIDARG;

    if (src->type == LINKING_NODE_INPUT && dst->type == LINKING_NODE_CALL)
    {
        const struct module_parameter *dst_parameter;

        call = &graph->calls[dst->index];
        if (src_parameter_index < 0 || (unsigned int)src_parameter_index >= graph->input_count
                || dst_parameter_index < 0 || (unsigned int)dst_parameter_index >= call->input_count)
            return E_INVALIDARG;
        if (call->input_sources[dst_parameter_index] != GRAPH_SOURCE_UNBOUND)
            return E_FAIL;
        dst_parameter = function_input_parameter(
                &call->module->functions[call->function_index], dst_parameter_index);
        if (!graph_module_parameters_compatible(&graph->inputs[src_parameter_index], dst_parameter))
            return E_INVALIDARG;
        call->input_sources[dst_parameter_index] = src_parameter_index;
        graph->inputs[src_parameter_index].used_mask = graph->inputs[src_parameter_index].mask;
        return S_OK;
    }
    if (src->type == LINKING_NODE_CALL && dst->type == LINKING_NODE_CALL)
    {
        const struct module_parameter *src_parameter, *dst_parameter;
        struct graph_call *src_call = &graph->calls[src->index];

        call = &graph->calls[dst->index];
        if (src_parameter_index != RETURN_PARAMETER_INDEX || src->index >= dst->index
                || dst_parameter_index < 0 || (unsigned int)dst_parameter_index >= call->input_count
                || call->input_sources[dst_parameter_index] != GRAPH_SOURCE_UNBOUND)
            return E_FAIL;
        src_parameter = function_return_parameter(
                &src_call->module->functions[src_call->function_index]);
        dst_parameter = function_input_parameter(
                &call->module->functions[call->function_index], dst_parameter_index);
        if (!module_parameters_compatible(src_parameter, dst_parameter))
            return E_INVALIDARG;
        if (src_call->output_temporary < 0 && graph->intermediate_count == INT_MAX)
            return E_OUTOFMEMORY;
        if (src_call->output_temporary < 0)
            src_call->output_temporary = graph->intermediate_count++;
        src_call->output_used = true;
        call->input_sources[dst_parameter_index] = GRAPH_SOURCE_CALL(src->index);
        return S_OK;
    }
    if (src->type == LINKING_NODE_CALL && dst->type == LINKING_NODE_OUTPUT)
    {
        const struct module_parameter *src_parameter;

        call = &graph->calls[src->index];
        if (src_parameter_index != RETURN_PARAMETER_INDEX || dst_parameter_index < 0
                || (unsigned int)dst_parameter_index >= graph->output_count
                || call->output_destination >= 0
                || graph->outputs[dst_parameter_index].used_mask)
            return E_INVALIDARG;
        src_parameter = function_return_parameter(
                &call->module->functions[call->function_index]);
        if (!graph_module_parameters_compatible(&graph->outputs[dst_parameter_index], src_parameter))
            return E_INVALIDARG;
        call->output_destination = dst_parameter_index;
        call->output_used = true;
        graph->outputs[dst_parameter_index].used_mask = graph->outputs[dst_parameter_index].mask;
        return S_OK;
    }
    return E_NOTIMPL;
}

static HRESULT WINAPI d3d11_function_linking_graph_PassValueWithSwizzle(ID3D11FunctionLinkingGraph *iface,
        ID3D11LinkingNode *src_iface, INT src_parameter_index, const char *src_swizzle,
        ID3D11LinkingNode *dst_iface, INT dst_parameter_index, const char *dst_swizzle)
{
    struct d3d11_function_linking_graph *graph = impl_from_ID3D11FunctionLinkingGraph(iface);
    const struct module_parameter *dst_parameter;
    struct d3d11_linking_node *src, *dst;
    struct graph_parameter *src_parameter;
    struct graph_call *call;
    unsigned int i, used_mask = 0;

    TRACE("iface %p, src_node %p, src_parameter_index %d, src_swizzle %s, dst_node %p, "
            "dst_parameter_index %d, dst_swizzle %s.\n", iface, src_iface,
            src_parameter_index, debugstr_a(src_swizzle), dst_iface, dst_parameter_index,
            debugstr_a(dst_swizzle));
    if (graph->finalized || !src_iface || !dst_iface || !src_swizzle
            || src_iface->lpVtbl != &d3d11_linking_node_vtbl
            || dst_iface->lpVtbl != &d3d11_linking_node_vtbl)
        return E_INVALIDARG;
    src = impl_from_ID3D11LinkingNode(src_iface);
    dst = impl_from_ID3D11LinkingNode(dst_iface);
    if (src->graph != graph || dst->graph != graph)
        return E_INVALIDARG;

    if (src->type != LINKING_NODE_INPUT || dst->type != LINKING_NODE_CALL)
        return E_NOTIMPL;
    call = &graph->calls[dst->index];
    if (src_parameter_index < 0 || (unsigned int)src_parameter_index >= graph->input_count
            || dst_parameter_index < 0 || (unsigned int)dst_parameter_index >= call->input_count
            || call->input_sources[dst_parameter_index] != GRAPH_SOURCE_UNBOUND)
        return E_INVALIDARG;
    src_parameter = &graph->inputs[src_parameter_index];
    if (!(dst_parameter = function_input_parameter(&call->module->functions[call->function_index],
            dst_parameter_index)))
        return E_FAIL;

    if (dst_swizzle || strlen(src_swizzle) != dst_parameter->columns
            || src_parameter->type != dst_parameter->type || src_parameter->rows != 1
            || dst_parameter->rows != 1 || dst_parameter->columns > src_parameter->columns)
        return E_NOTIMPL;
    for (i = 0; i < dst_parameter->columns; ++i)
    {
        if (src_swizzle[i] != "xyzw"[i])
            return E_NOTIMPL;
        used_mask |= 1u << i;
    }

    call->input_sources[dst_parameter_index] = src_parameter_index;
    src_parameter->used_mask |= used_mask;
    return S_OK;
}

static HRESULT WINAPI d3d11_function_linking_graph_GetLastError(ID3D11FunctionLinkingGraph *iface,
        ID3DBlob **error)
{
    if (!error)
        return E_INVALIDARG;
    *error = NULL;
    return S_FALSE;
}

static HRESULT WINAPI d3d11_function_linking_graph_GenerateHlsl(ID3D11FunctionLinkingGraph *iface,
        UINT flags, ID3DBlob **buffer)
{
    FIXME("iface %p, flags %#x, buffer %p not implemented.\n", iface, flags, buffer);
    if (buffer)
        *buffer = NULL;
    return E_NOTIMPL;
}

static const struct ID3D11FunctionLinkingGraphVtbl d3d11_function_linking_graph_vtbl =
{
    d3d11_function_linking_graph_QueryInterface,
    d3d11_function_linking_graph_AddRef,
    d3d11_function_linking_graph_Release,
    d3d11_function_linking_graph_CreateModuleInstance,
    d3d11_function_linking_graph_SetInputSignature,
    d3d11_function_linking_graph_SetOutputSignature,
    d3d11_function_linking_graph_CallFunction,
    d3d11_function_linking_graph_PassValue,
    d3d11_function_linking_graph_PassValueWithSwizzle,
    d3d11_function_linking_graph_GetLastError,
    d3d11_function_linking_graph_GenerateHlsl,
};

HRESULT WINAPI D3DCreateFunctionLinkingGraph(UINT flags, ID3D11FunctionLinkingGraph **graph)
{
    struct d3d11_function_linking_graph *object;

    TRACE("flags %#x, graph %p.\n", flags, graph);
    if (flags || !graph)
        return E_INVALIDARG;
    *graph = NULL;
    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;
    object->ID3D11FunctionLinkingGraph_iface.lpVtbl = &d3d11_function_linking_graph_vtbl;
    object->refcount = 1;
    *graph = &object->ID3D11FunctionLinkingGraph_iface;
    return S_OK;
}

static HRESULT WINAPI d3d11_linker_QueryInterface(ID3D11Linker *iface, REFIID riid, void **object)
{
    if (!object)
        return E_POINTER;
    if (IsEqualGUID(riid, &IID_ID3D11Linker) || IsEqualGUID(riid, &IID_IUnknown))
    {
        IUnknown_AddRef((IUnknown *)iface);
        *object = iface;
        return S_OK;
    }
    *object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI d3d11_linker_AddRef(ID3D11Linker *iface)
{
    return InterlockedIncrement(&impl_from_ID3D11Linker(iface)->refcount);
}

static ULONG WINAPI d3d11_linker_Release(ID3D11Linker *iface)
{
    struct d3d11_linker *linker = impl_from_ID3D11Linker(iface);
    ULONG refcount = InterlockedDecrement(&linker->refcount);
    unsigned int i;

    if (!refcount)
    {
        for (i = 0; i < linker->library_count; ++i)
            IUnknown_Release((IUnknown *)&linker->libraries[i]->ID3D11ModuleInstance_iface);
        free(linker->libraries);
        free(linker);
    }
    return refcount;
}

static bool parse_semantic(const char *semantic, char **name, unsigned int *index)
{
    const char *digits = semantic + strlen(semantic);
    char *end;
    unsigned long value;
    size_t length;

    while (digits > semantic && digits[-1] >= '0' && digits[-1] <= '9')
        --digits;
    *index = 0;
    if (*digits)
    {
        value = strtoul(digits, &end, 10);
        if (*end || value > UINT_MAX)
            return false;
        *index = value;
    }
    length = digits - semantic;
    if (!(*name = malloc(length + 1)))
        return false;
    memcpy(*name, semantic, length);
    (*name)[length] = 0;
    return true;
}

static enum vkd3d_shader_sysval_semantic semantic_sysval(const char *semantic)
{
    if (!ascii_strcasecmp(semantic, "SV_POSITION"))
        return VKD3D_SHADER_SV_POSITION;
    if (!ascii_strcasecmp(semantic, "SV_TARGET"))
        return VKD3D_SHADER_SV_TARGET;
    if (!ascii_strcasecmp(semantic, "SV_PRIMITIVEID"))
        return VKD3D_SHADER_SV_PRIMITIVE_ID;
    if (!ascii_strcasecmp(semantic, "SV_ISFRONTFACE"))
        return VKD3D_SHADER_SV_IS_FRONT_FACE;
    if (!ascii_strcasecmp(semantic, "SV_SAMPLEINDEX"))
        return VKD3D_SHADER_SV_SAMPLE_INDEX;
    return VKD3D_SHADER_SV_NONE;
}

static void free_link_signature(struct vkd3d_shader_signature *signature)
{
    unsigned int i;
    for (i = 0; i < signature->element_count; ++i)
        free((void *)signature->elements[i].semantic_name);
    free(signature->elements);
}

static HRESULT build_link_signature(const struct graph_parameter *parameters, unsigned int count,
        struct vkd3d_shader_signature *signature, unsigned int **interpolation_modes)
{
    struct vkd3d_shader_signature_element *elements;
    unsigned int *modes = NULL;
    unsigned int i;

    if (!(elements = calloc(count, sizeof(*elements))) && count)
        return E_OUTOFMEMORY;
    if (interpolation_modes && !(modes = calloc(count, sizeof(*modes))) && count)
    {
        free(elements);
        return E_OUTOFMEMORY;
    }

    for (i = 0; i < count; ++i)
    {
        if (!parse_semantic(parameters[i].semantic_name,
                (char **)&elements[i].semantic_name, &elements[i].semantic_index))
            goto fail;
        elements[i].sysval_semantic = semantic_sysval(elements[i].semantic_name);
        elements[i].component_type = VKD3D_SHADER_COMPONENT_FLOAT;
        elements[i].register_index = parameters[i].register_index;
        elements[i].mask = parameters[i].mask;
        elements[i].used_mask = parameters[i].used_mask;
        elements[i].min_precision = VKD3D_SHADER_MINIMUM_PRECISION_NONE;
        if (modes)
            modes[i] = parameters[i].interpolation;
    }
    signature->elements = elements;
    signature->element_count = count;
    if (interpolation_modes)
        *interpolation_modes = modes;
    return S_OK;

fail:
    while (i--)
        free((void *)elements[i].semantic_name);
    free(modes);
    free(elements);
    return E_OUTOFMEMORY;
}

static HRESULT parse_target(const char *target, enum vkd3d_shader_dxbc_link_stage *stage,
        unsigned int *major, unsigned int *minor)
{
    if (!strcmp(target, "ps_5_0"))
    {
        *stage = VKD3D_SHADER_DXBC_LINK_STAGE_PIXEL;
        *major = 5;
        *minor = 0;
        return S_OK;
    }
    if (!strcmp(target, "ps_4_0") || !strcmp(target, "ps_4_0_level_9_3"))
    {
        *stage = VKD3D_SHADER_DXBC_LINK_STAGE_PIXEL;
        *major = 4;
        *minor = 0;
        return S_OK;
    }
    return E_NOTIMPL;
}

static const struct module_parameter *function_input_parameter(
        const struct module_function *function, unsigned int input_index)
{
    unsigned int i;
    for (i = 0; i < function->parameter_count; ++i)
        if ((function->parameters[i].flags & D3D_PF_IN) && !input_index--)
            return &function->parameters[i];
    return NULL;
}

static const struct module_parameter *function_return_parameter(const struct module_function *function)
{
    unsigned int i;
    for (i = 0; i < function->parameter_count; ++i)
        if (function->parameters[i].flags & D3D_PF_OUT)
            return &function->parameters[i];
    return NULL;
}

static bool linker_has_module(const struct d3d11_linker *linker, const struct d3d11_module *module)
{
    unsigned int i;
    for (i = 0; i < linker->library_count; ++i)
        if (linker->libraries[i]->u.module == module)
            return true;
    return false;
}

struct multicall_function_maps
{
    unsigned int *inputs;
    enum vkd3d_shader_dxbc_link_register_type *input_types;
    unsigned int *outputs;
    enum vkd3d_shader_dxbc_link_register_type *output_types;
};

static unsigned int multicall_output_copy_count(const struct d3d11_function_linking_graph *graph)
{
    unsigned int count = 0, i;

    for (i = 0; i < graph->call_count; ++i)
        if (graph->calls[i].output_destination >= 0 && graph->calls[i].output_temporary >= 0)
            ++count;
    return count;
}

static void multicall_function_maps_cleanup(struct multicall_function_maps *maps)
{
    free(maps->output_types);
    free(maps->outputs);
    free(maps->input_types);
    free(maps->inputs);
}

static HRESULT build_multicall_function(const struct d3d11_function_linking_graph *graph,
        unsigned int call_index, struct vkd3d_shader_dxbc_link_function *link_function,
        struct multicall_function_maps *maps)
{
    const struct graph_call *call = &graph->calls[call_index];
    const struct module_function *function = &call->module->functions[call->function_index];
    const struct module_parameter *parameter, *return_parameter;
    unsigned int input_count = 0, output_count, i;

    for (i = 0; i < function->input_count; ++i)
    {
        if (!(parameter = function_input_parameter(function, i))
                || parameter->first_in_register == UINT_MAX)
            return E_FAIL;
        input_count = max(input_count, parameter->first_in_register + 1);
    }
    if (!(return_parameter = function_return_parameter(function))
            || return_parameter->first_out_register == UINT_MAX)
        return E_FAIL;
    output_count = return_parameter->first_out_register + 1;

    if ((input_count && (!(maps->inputs = calloc(input_count, sizeof(*maps->inputs)))
            || !(maps->input_types = calloc(input_count, sizeof(*maps->input_types)))))
            || !(maps->outputs = calloc(output_count, sizeof(*maps->outputs)))
            || !(maps->output_types = calloc(output_count, sizeof(*maps->output_types))))
        return E_OUTOFMEMORY;
    for (i = 0; i < input_count; ++i)
        maps->inputs[i] = VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER;
    for (i = 0; i < output_count; ++i)
        maps->outputs[i] = VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER;

    for (i = 0; i < function->input_count; ++i)
    {
        int source = call->input_sources[i];

        parameter = function_input_parameter(function, i);
        if (source == GRAPH_SOURCE_UNBOUND)
            return E_FAIL;
        if (GRAPH_SOURCE_IS_CALL(source))
        {
            const struct graph_call *source_call = &graph->calls[GRAPH_SOURCE_CALL_INDEX(source)];

            if (source_call->output_temporary < 0)
                return E_FAIL;
            maps->inputs[parameter->first_in_register] = source_call->output_temporary;
            maps->input_types[parameter->first_in_register] = VKD3D_SHADER_DXBC_LINK_REGISTER_TEMP;
        }
        else
        {
            maps->inputs[parameter->first_in_register] = graph->inputs[source].register_index;
            maps->input_types[parameter->first_in_register] = VKD3D_SHADER_DXBC_LINK_REGISTER_INPUT;
        }
    }

    if (call->output_temporary >= 0)
    {
        maps->outputs[return_parameter->first_out_register] = call->output_temporary;
        maps->output_types[return_parameter->first_out_register] =
                VKD3D_SHADER_DXBC_LINK_REGISTER_TEMP;
    }
    else if (call->output_destination >= 0)
    {
        maps->outputs[return_parameter->first_out_register] =
                graph->outputs[call->output_destination].register_index;
        maps->output_types[return_parameter->first_out_register] =
                VKD3D_SHADER_DXBC_LINK_REGISTER_OUTPUT;
    }
    else
    {
        return E_FAIL;
    }

    link_function->source.code = function->data;
    link_function->source.size = function->size;
    link_function->input_register_map = maps->inputs;
    link_function->input_register_types = maps->input_types;
    link_function->input_register_map_count = input_count;
    link_function->output_register_map = maps->outputs;
    link_function->output_register_types = maps->output_types;
    link_function->output_register_map_count = output_count;
    return S_OK;
}

static HRESULT link_multicall_graph(struct d3d11_linker *linker,
        struct d3d11_function_linking_graph *graph, const char *target_name,
        ID3DBlob **shader, ID3DBlob **error)
{
    struct vkd3d_shader_dxbc_link_function *functions = NULL;
    struct vkd3d_shader_dxbc_link_output_copy *output_copies = NULL;
    struct multicall_function_maps *maps = NULL;
    struct vkd3d_shader_dxbc_link_info link_info = {0};
    struct vkd3d_shader_code output = {0};
    unsigned int *input_modes = NULL;
    enum vkd3d_shader_dxbc_link_stage stage;
    unsigned int major, minor, output_copy_count, output_copy_index = 0, i;
    char *messages = NULL;
    HRESULT hr = E_FAIL;
    int ret;

    if (FAILED(hr = parse_target(target_name, &stage, &major, &minor)))
        return hr;
    if (!(functions = calloc(graph->call_count, sizeof(*functions)))
            || !(maps = calloc(graph->call_count, sizeof(*maps))))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    output_copy_count = multicall_output_copy_count(graph);
    if (output_copy_count && !(output_copies = calloc(output_copy_count, sizeof(*output_copies))))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    for (i = 0; i < graph->call_count; ++i)
    {
        if (!linker_has_module(linker, graph->calls[i].module))
        {
            hr = E_FAIL;
            goto done;
        }
        if (FAILED(hr = build_multicall_function(graph, i, &functions[i], &maps[i])))
            goto done;
        if (graph->calls[i].output_destination >= 0 && graph->calls[i].output_temporary >= 0)
        {
            output_copies[output_copy_index].temporary_register = graph->calls[i].output_temporary;
            output_copies[output_copy_index].output_register =
                    graph->outputs[graph->calls[i].output_destination].register_index;
            output_copies[output_copy_index].write_mask =
                    graph->outputs[graph->calls[i].output_destination].mask;
            ++output_copy_index;
        }
    }
    if (FAILED(hr = build_link_signature(graph->inputs, graph->input_count,
            &link_info.input_signature, &input_modes))
            || FAILED(hr = build_link_signature(graph->outputs, graph->output_count,
            &link_info.output_signature, NULL)))
        goto done;

    link_info.type = VKD3D_SHADER_STRUCTURE_TYPE_DXBC_LINK_INFO;
    link_info.stage = stage;
    link_info.major_version = major;
    link_info.minor_version = minor;
    link_info.input_interpolation_modes = input_modes;
    link_info.functions = functions;
    link_info.function_count = graph->call_count;
    link_info.output_copies = output_copies;
    link_info.output_copy_count = output_copy_count;

    ret = vkd3d_shader_link_d3d11(&link_info, &output, &messages);
    if (ret < 0)
    {
        if (error && messages && SUCCEEDED(D3DCreateBlob(strlen(messages) + 1, error)))
            memcpy(ID3D10Blob_GetBufferPointer(*error), messages, strlen(messages) + 1);
        hr = ret == VKD3D_ERROR_OUT_OF_MEMORY ? E_OUTOFMEMORY : E_FAIL;
        goto done;
    }
    if (FAILED(hr = D3DCreateBlob(output.size, shader)))
        goto done;
    memcpy(ID3D10Blob_GetBufferPointer(*shader), output.code, output.size);
    hr = S_OK;

done:
    if (FAILED(hr) && shader && *shader)
    {
        ID3D10Blob_Release(*shader);
        *shader = NULL;
    }
    vkd3d_shader_free_messages(messages);
    vkd3d_shader_free_shader_code(&output);
    free_link_signature(&link_info.input_signature);
    free_link_signature(&link_info.output_signature);
    free(input_modes);
    if (maps)
        for (i = 0; i < graph->call_count; ++i)
            multicall_function_maps_cleanup(&maps[i]);
    free(maps);
    free(output_copies);
    free(functions);
    return hr;
}

static HRESULT WINAPI d3d11_linker_Link(ID3D11Linker *iface, ID3D11ModuleInstance *instance_iface,
        const char *instance_name, const char *target_name, UINT flags, ID3DBlob **shader, ID3DBlob **error)
{
    struct d3d11_linker *linker = impl_from_ID3D11Linker(iface);
    struct vkd3d_shader_dxbc_link_info link_info = {0};
    struct d3d11_function_linking_graph *graph;
    struct d3d11_module_instance *instance;
    const struct module_parameter *parameter, *return_parameter;
    const struct module_function *function;
    struct vkd3d_shader_code output = {0};
    unsigned int *input_modes = NULL;
    unsigned int *input_map = NULL, *output_map = NULL;
    unsigned int input_map_count = 0, output_map_count = 0;
    enum vkd3d_shader_dxbc_link_stage stage;
    unsigned int major, minor, i;
    char *messages = NULL;
    int ret;
    HRESULT hr;

    TRACE("iface %p, instance %p, instance_name %s, target_name %s, flags %#x, shader %p, "
            "error %p.\n", iface, instance_iface, debugstr_a(instance_name),
            debugstr_a(target_name), flags, shader, error);
    if (shader)
        *shader = NULL;
    if (error)
        *error = NULL;
    if (!instance_iface || instance_iface->lpVtbl != &d3d11_module_instance_vtbl
            || !instance_name || !target_name || flags || !shader)
        return E_INVALIDARG;
    instance = impl_from_ID3D11ModuleInstance(instance_iface);
    if (instance->kind != MODULE_INSTANCE_GRAPH)
        return E_INVALIDARG;
    graph = instance->u.graph;
    if (!graph->finalized || !graph->call_count)
        return E_FAIL;
    if (graph->call_count > 1)
        return link_multicall_graph(linker, graph, target_name, shader, error);
    if (!linker_has_module(linker, graph->calls[0].module))
        return E_FAIL;
    if (FAILED(hr = parse_target(target_name, &stage, &major, &minor)))
        return hr;

    function = &graph->calls[0].module->functions[graph->calls[0].function_index];
    for (i = 0; i < function->input_count; ++i)
    {
        parameter = function_input_parameter(function, i);
        if (!parameter || parameter->first_in_register == UINT_MAX)
            return E_FAIL;
        input_map_count = max(input_map_count, parameter->first_in_register + 1);
    }
    if (!(return_parameter = function_return_parameter(function))
            || return_parameter->first_out_register == UINT_MAX)
        return E_FAIL;
    output_map_count = return_parameter->first_out_register + 1;

    if ((input_map_count && !(input_map = calloc(input_map_count, sizeof(*input_map))))
            || !(output_map = calloc(output_map_count, sizeof(*output_map))))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    for (i = 0; i < input_map_count; ++i)
        input_map[i] = VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER;
    for (i = 0; i < output_map_count; ++i)
        output_map[i] = VKD3D_SHADER_DXBC_LINK_UNUSED_REGISTER;
    for (i = 0; i < function->input_count; ++i)
    {
        parameter = function_input_parameter(function, i);
        input_map[parameter->first_in_register] = graph->inputs[
                graph->calls[0].input_sources[i]].register_index;
    }
    output_map[return_parameter->first_out_register] = graph->outputs[
            graph->calls[0].output_destination].register_index;

    if (FAILED(hr = build_link_signature(graph->inputs, graph->input_count,
            &link_info.input_signature, &input_modes))
            || FAILED(hr = build_link_signature(graph->outputs, graph->output_count,
            &link_info.output_signature, NULL)))
        goto done;

    link_info.type = VKD3D_SHADER_STRUCTURE_TYPE_DXBC_LINK_INFO;
    link_info.stage = stage;
    link_info.major_version = major;
    link_info.minor_version = minor;
    link_info.input_interpolation_modes = input_modes;
    link_info.input_register_map = input_map;
    link_info.input_register_map_count = input_map_count;
    link_info.output_register_map = output_map;
    link_info.output_register_map_count = output_map_count;

    link_info.functions = &(struct vkd3d_shader_dxbc_link_function)
    {
        .source = {function->data, function->size},
        .input_register_map = input_map,
        .input_register_map_count = input_map_count,
        .output_register_map = output_map,
        .output_register_map_count = output_map_count,
    };
    link_info.function_count = 1;

    ret = vkd3d_shader_link_d3d11(&link_info, &output, &messages);
    if (ret < 0)
    {
        if (error && messages && SUCCEEDED(D3DCreateBlob(strlen(messages) + 1, error)))
            memcpy(ID3D10Blob_GetBufferPointer(*error), messages, strlen(messages) + 1);
        hr = ret == VKD3D_ERROR_OUT_OF_MEMORY ? E_OUTOFMEMORY : E_FAIL;
        goto done;
    }
    if (FAILED(hr = D3DCreateBlob(output.size, shader)))
        goto done;
    memcpy(ID3D10Blob_GetBufferPointer(*shader), output.code, output.size);
    hr = S_OK;

done:
    if (FAILED(hr) && shader && *shader)
    {
        ID3D10Blob_Release(*shader);
        *shader = NULL;
    }
    vkd3d_shader_free_messages(messages);
    vkd3d_shader_free_shader_code(&output);
    free_link_signature(&link_info.input_signature);
    free_link_signature(&link_info.output_signature);
    free(input_modes);
    free(input_map);
    free(output_map);
    return hr;
}

static HRESULT WINAPI d3d11_linker_UseLibrary(ID3D11Linker *iface, ID3D11ModuleInstance *instance_iface)
{
    struct d3d11_linker *linker = impl_from_ID3D11Linker(iface);
    struct d3d11_module_instance **libraries;
    struct d3d11_module_instance *instance;
    unsigned int i;

    if (!instance_iface || instance_iface->lpVtbl != &d3d11_module_instance_vtbl)
        return E_INVALIDARG;
    instance = impl_from_ID3D11ModuleInstance(instance_iface);
    if (instance->kind != MODULE_INSTANCE_LIBRARY)
        return E_INVALIDARG;
    for (i = 0; i < linker->library_count; ++i)
        if (linker->libraries[i] == instance)
            return S_FALSE;
    if (linker->library_count == UINT_MAX
            || !(libraries = realloc_array(linker->libraries,
            linker->library_count + 1, sizeof(*libraries))))
        return E_OUTOFMEMORY;
    linker->libraries = libraries;
    linker->libraries[linker->library_count++] = instance;
    IUnknown_AddRef((IUnknown *)instance_iface);
    return S_OK;
}

static HRESULT WINAPI d3d11_linker_AddClipPlaneFromCBuffer(ID3D11Linker *iface,
        UINT buffer_slot, UINT buffer_entry)
{
    FIXME("iface %p, buffer_slot %u, buffer_entry %u not implemented.\n",
            iface, buffer_slot, buffer_entry);
    return E_NOTIMPL;
}

static const struct ID3D11LinkerVtbl d3d11_linker_vtbl =
{
    d3d11_linker_QueryInterface,
    d3d11_linker_AddRef,
    d3d11_linker_Release,
    d3d11_linker_Link,
    d3d11_linker_UseLibrary,
    d3d11_linker_AddClipPlaneFromCBuffer,
};

HRESULT WINAPI D3DCreateLinker(ID3D11Linker **linker)
{
    struct d3d11_linker *object;

    TRACE("linker %p.\n", linker);
    if (!linker)
        return E_INVALIDARG;
    *linker = NULL;
    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;
    object->ID3D11Linker_iface.lpVtbl = &d3d11_linker_vtbl;
    object->refcount = 1;
    *linker = &object->ID3D11Linker_iface;
    return S_OK;
}
