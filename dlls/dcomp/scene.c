/*
 * Immutable composition scene geometry
 *
 * Copyright 2026 Parminder Sandhal
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <limits.h>
#include "dcomp_private.h"

struct scene_vertex { double x, y, u, v; };
struct scene_clip
{
    unsigned int refs, count;
    struct scene_vertex vertices[];
};
struct scene_node
{
    double matrix[6];
    double layout_size[2];
    struct scene_clip *clip;
    unsigned int source;
    BOOL linear, scale_content;
};
struct dcomp_scene
{
    unsigned int count;
    struct scene_node *nodes;
    wine_dxgi_composition_primitive *primitives;
    float *vertices;
    struct scene_vertex *scratch[2];
    size_t scratch_capacity, vertex_capacity;
};

static double distance(const struct scene_vertex *a, const struct scene_vertex *b, const struct scene_vertex *v)
{
    return (b->x - a->x) * (v->y - a->y) - (b->y - a->y) * (v->x - a->x);
}

/* Both polygons are convex; each clipping edge can add at most one vertex.
 * Preserve texture coordinates at intersections, including mirrored transforms. */
static unsigned int clip_polygon(struct scene_vertex **input, struct scene_vertex **scratch,
        unsigned int count, const struct scene_vertex *clip, unsigned int clip_count)
{
    struct scene_vertex *src = *input, *dst = *scratch, *swap;
    struct scene_vertex previous, current;
    unsigned int edge, i, output_count;
    double before, after, t;

    for (edge = 0; edge < clip_count && count; ++edge)
    {
        previous = src[count - 1];
        before = distance(&clip[edge], &clip[(edge + 1) % clip_count], &previous);
        output_count = 0;
        for (i = 0; i < count; ++i)
        {
            current = src[i];
            after = distance(&clip[edge], &clip[(edge + 1) % clip_count], &current);
            if ((before >= 0.0) != (after >= 0.0))
            {
                t = before / (before - after);
                dst[output_count++] = (struct scene_vertex)
                {
                    previous.x + t * (current.x - previous.x), previous.y + t * (current.y - previous.y),
                    previous.u + t * (current.u - previous.u), previous.v + t * (current.v - previous.v),
                };
            }
            if (after >= 0.0) dst[output_count++] = current;
            previous = current;
            before = after;
        }
        swap = src; src = dst; dst = swap;
        count = output_count;
    }
    *input = src; *scratch = dst;
    return count;
}

static BOOL transform_vertex(struct scene_vertex *v, const double *matrix, double x, double y, double u, double w)
{
    v->x = x * matrix[0] + y * matrix[2] + matrix[4];
    v->y = x * matrix[1] + y * matrix[3] + matrix[5];
    v->u = u; v->v = w;
    return isfinite(v->x) && isfinite(v->y) && fabs(v->x) <= FLT_MAX && fabs(v->y) <= FLT_MAX;
}

static BOOL compose_matrix(double *out, const struct dcomp_scene_node *node, const double *parent)
{
    double local[6];
    unsigned int i;

    for (i = 0; i < 6; ++i)
    {
        if (!isfinite(node->matrix[i])) return FALSE;
        local[i] = node->matrix[i];
    }
    if (!isfinite(node->offset[0]) || !isfinite(node->offset[1])) return FALSE;
    local[4] += node->offset[0] * local[0] + node->offset[1] * local[2];
    local[5] += node->offset[0] * local[1] + node->offset[1] * local[3];
    if (parent)
    {
        out[0] = local[0] * parent[0] + local[1] * parent[2];
        out[1] = local[0] * parent[1] + local[1] * parent[3];
        out[2] = local[2] * parent[0] + local[3] * parent[2];
        out[3] = local[2] * parent[1] + local[3] * parent[3];
        out[4] = local[4] * parent[0] + local[5] * parent[2] + parent[4];
        out[5] = local[4] * parent[1] + local[5] * parent[3] + parent[5];
    }
    else memcpy(out, local, sizeof(local));
    for (i = 0; i < 6; ++i)
        if (!isfinite(out[i]) || fabs(out[i]) > FLT_MAX) return FALSE;
    return TRUE;
}

static void release_clip(struct scene_clip *clip)
{
    if (clip && !--clip->refs) free(clip);
}

static HRESULT create_clip(const struct dcomp_scene_node *node, const double *matrix,
        struct scene_clip *parent, struct scene_clip **out)
{
    struct scene_vertex quad[4], *input = NULL, *scratch = NULL, *first, *second, swap;
    struct scene_clip *clip;
    size_t capacity = 4 + (parent ? (size_t)parent->count : 0), bytes;
    unsigned int count = 4, i;
    double area;
    HRESULT hr = E_OUTOFMEMORY;

    *out = NULL;
    if (node->has_clip)
        for (i = 0; i < 4; ++i) if (!isfinite(node->clip[i])) return E_INVALIDARG;
    if (!node->has_clip || (parent && !parent->count))
    {
        if ((*out = parent)) ++parent->refs;
        return S_OK;
    }
    if (node->clip[0] >= node->clip[2] || node->clip[1] >= node->clip[3]) count = 0;
    if (count)
    {
        if (!transform_vertex(&quad[0], matrix, node->clip[0], node->clip[1], 0, 0)
                || !transform_vertex(&quad[1], matrix, node->clip[2], node->clip[1], 0, 0)
                || !transform_vertex(&quad[2], matrix, node->clip[2], node->clip[3], 0, 0)
                || !transform_vertex(&quad[3], matrix, node->clip[0], node->clip[3], 0, 0))
            return E_INVALIDARG;
        area = distance(&quad[0], &quad[1], &quad[2]);
        if (!area) count = 0;
        else if (area < 0) { swap = quad[1]; quad[1] = quad[3]; quad[3] = swap; }
    }
    if (capacity > UINT_MAX || capacity > (SIZE_MAX - sizeof(*clip)) / sizeof(*input)) return E_OUTOFMEMORY;
    bytes = capacity * sizeof(*input);
    if (count && parent)
    {
        if (!(input = malloc(bytes)) || !(scratch = malloc(bytes))) goto done;
        memcpy(input, quad, sizeof(quad));
        first = input; second = scratch;
        count = clip_polygon(&first, &second, count, parent->vertices, parent->count);
    }
    else first = quad;
    if (!(clip = malloc(sizeof(*clip) + count * sizeof(*input)))) goto done;
    clip->refs = 1;
    clip->count = count;
    memcpy(clip->vertices, first, count * sizeof(*input));
    *out = clip;
    hr = S_OK;
done:
    free(input); free(scratch);
    return hr;
}

void dcomp_scene_destroy(struct dcomp_scene *scene)
{
    unsigned int i;

    if (!scene) return;
    for (i = 0; i < scene->count; ++i) release_clip(scene->nodes[i].clip);
    free(scene->nodes);
    free(scene->primitives);
    free(scene->vertices);
    free(scene->scratch[0]); free(scene->scratch[1]);
    free(scene);
}

HRESULT dcomp_scene_create(const struct dcomp_scene_node *nodes, unsigned int count,
        const unsigned int *source_map, unsigned int source_count, struct dcomp_scene **out)
{
    struct dcomp_scene *scene;
    struct scene_node *node, *parent;
    size_t capacity, triangles;
    unsigned int i;
    HRESULT hr = E_OUTOFMEMORY;

    *out = NULL;
    if ((count && !nodes) || (source_count && !source_map)) return E_INVALIDARG;
    if (!(scene = calloc(1, sizeof(*scene)))) return E_OUTOFMEMORY;
    if (count && !(scene->nodes = calloc(count, sizeof(*scene->nodes)))) goto fail;
    scene->count = count;
    for (i = 0; i < count; ++i)
    {
        node = &scene->nodes[i];
        hr = E_INVALIDARG;
        if (nodes[i].parent != DCOMP_SCENE_NONE && nodes[i].parent >= i) goto fail;
        if (nodes[i].source != DCOMP_SCENE_NONE && nodes[i].source >= source_count) goto fail;
        parent = nodes[i].parent == DCOMP_SCENE_NONE ? NULL : &scene->nodes[nodes[i].parent];
        if (!compose_matrix(node->matrix, &nodes[i], parent ? parent->matrix : NULL)) goto fail;
        if (!isfinite(nodes[i].layout_size[0]) || !isfinite(nodes[i].layout_size[1])
                || nodes[i].layout_size[0] < 0.0f || nodes[i].layout_size[1] < 0.0f) goto fail;
        node->layout_size[0] = nodes[i].layout_size[0];
        node->layout_size[1] = nodes[i].layout_size[1];
        node->scale_content = nodes[i].scale_content;
        node->source = nodes[i].source == DCOMP_SCENE_NONE ? DCOMP_SCENE_NONE : source_map[nodes[i].source];
        switch (nodes[i].filter)
        {
            case DCOMP_FILTER_NEAREST: node->linear = FALSE; break;
            case DCOMP_FILTER_LINEAR: node->linear = TRUE; break;
            case DCOMP_FILTER_INHERIT: node->linear = parent ? parent->linear : FALSE; break;
            default: goto fail;
        }
        if (FAILED(hr = create_clip(&nodes[i], node->matrix, parent ? parent->clip : NULL, &node->clip))) goto fail;
        hr = E_OUTOFMEMORY;
        if (node->clip && node->clip->count > UINT_MAX - 4) goto fail;
        capacity = 4 + (node->clip ? (size_t)node->clip->count : 0);
        if (capacity - 2 > INT_MAX / 3) goto fail;
        if (capacity > scene->scratch_capacity) scene->scratch_capacity = capacity;
        triangles = (capacity - 2) * 3;
        hr = E_OUTOFMEMORY;
        if (triangles > INT_MAX || scene->vertex_capacity > INT_MAX - triangles) goto fail;
        scene->vertex_capacity += triangles;
    }
    hr = E_OUTOFMEMORY;
    if (count && !(scene->primitives = calloc(count, sizeof(*scene->primitives)))) goto fail;
    if (scene->vertex_capacity && !(scene->vertices = calloc(scene->vertex_capacity, 4 * sizeof(float)))) goto fail;
    if (scene->scratch_capacity && (!(scene->scratch[0] = calloc(scene->scratch_capacity, sizeof(*scene->scratch[0])))
            || !(scene->scratch[1] = calloc(scene->scratch_capacity, sizeof(*scene->scratch[1]))))) goto fail;
    *out = scene;
    return S_OK;
fail:
    dcomp_scene_destroy(scene);
    return hr;
}

HRESULT dcomp_scene_draw(struct dcomp_scene *scene, IWineDXGICompositionTarget4 *target,
        const struct dcomp_scene_frame *frames)
{
    unsigned int i, j, k, count, primitive_count = 0, vertex_count = 0;
    const struct dcomp_scene_frame *frame;
    const struct scene_node *node;
    struct scene_vertex *polygon, *scratch, *vertex;
    wine_dxgi_composition_primitive *primitive;
    double width, height;
    float *out;

    for (i = 0; i < scene->count; ++i)
    {
        node = &scene->nodes[i];
        if (node->source == DCOMP_SCENE_NONE || (node->clip && !node->clip->count)) continue;
        frame = &frames[node->source];
        if (!frame->image) continue;
        width = frame->width;
        height = frame->height;
        if (node->scale_content && node->layout_size[0] > 0.0 && node->layout_size[1] > 0.0)
        {
            width = node->layout_size[0];
            height = node->layout_size[1];
        }
        polygon = scene->scratch[0]; scratch = scene->scratch[1];
        if (!transform_vertex(&polygon[0], node->matrix, 0, 0, 0, 0)
                || !transform_vertex(&polygon[1], node->matrix, width, 0, 1, 0)
                || !transform_vertex(&polygon[2], node->matrix, width, height, 1, 1)
                || !transform_vertex(&polygon[3], node->matrix, 0, height, 0, 1)) return E_INVALIDARG;
        count = node->clip ? clip_polygon(&polygon, &scratch, 4, node->clip->vertices, node->clip->count) : 4;
        if (count < 3) continue;
        primitive = &scene->primitives[primitive_count++];
        primitive->image = frame->image;
        primitive->alpha_mode = frame->alpha_mode;
        primitive->linear_filter = node->linear;
        primitive->start_vertex = vertex_count;
        primitive->vertex_count = 3 * (count - 2);
        for (j = 1; j + 1 < count; ++j)
            for (k = 0; k < 3; ++k)
            {
                vertex = &polygon[k ? j + k - 1 : 0];
                out = &scene->vertices[(size_t)vertex_count++ * 4];
                out[0] = vertex->x; out[1] = vertex->y; out[2] = vertex->u; out[3] = vertex->v;
            }
    }
    return IWineDXGICompositionTarget4_present_primitives(target, primitive_count, scene->primitives,
            vertex_count, scene->vertices);
}
