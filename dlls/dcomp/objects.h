/*
 * Static DirectComposition transform and clip objects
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

#ifndef __WINE_DCOMP_OBJECTS_H
#define __WINE_DCOMP_OBJECTS_H

#include "dcomp.h"

enum dcomp_object_type
{
    DCOMP_OBJECT_TRANSLATE, DCOMP_OBJECT_SCALE, DCOMP_OBJECT_ROTATE,
    DCOMP_OBJECT_SKEW, DCOMP_OBJECT_MATRIX, DCOMP_OBJECT_GROUP, DCOMP_OBJECT_CLIP,
    DCOMP_OBJECT_EFFECT_GROUP, DCOMP_OBJECT_MATRIX3D,
};

struct dcomp_object;
struct dcomp_object_capture
{
    struct dcomp_object *object;
    float values[16];
};

extern SRWLOCK dcomp_graph_lock;

HRESULT dcomp_object_create(IDCompositionDevice *device, enum dcomp_object_type type, void **out);
HRESULT dcomp_transform_group_create(IDCompositionDevice *device, IDCompositionTransform **members,
        unsigned int count, IDCompositionTransform **out);
struct dcomp_object *dcomp_transform_from_iface(IDCompositionTransform *iface);
struct dcomp_object *dcomp_clip_from_iface(IDCompositionClip *iface);
struct dcomp_object *dcomp_effect_from_iface(IDCompositionEffect *iface);
BOOL dcomp_object_has_device(struct dcomp_object *object, IDCompositionDevice *device);
ULONG dcomp_object_addref(struct dcomp_object *object);
ULONG dcomp_object_release(struct dcomp_object *object);

/* Capture, adopt and geometry reads require dcomp_graph_lock. Capture retains
 * objects and evaluates the immutable group DAG once in creation order.
 * Releasing a capture may release a device and must run outside that lock. */
HRESULT dcomp_objects_capture(IDCompositionDevice *device, struct dcomp_object_capture **out, unsigned int *count);
void dcomp_objects_adopt(const struct dcomp_object_capture *capture, unsigned int count);
void dcomp_objects_release_capture(struct dcomp_object_capture *capture, unsigned int count);
HRESULT dcomp_transform_get_matrix(struct dcomp_object *object, float matrix[6]);
void dcomp_clip_get_rect(struct dcomp_object *object, IDCompositionDevice *device, float rect[4]);

#endif
