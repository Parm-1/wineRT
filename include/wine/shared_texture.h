/* Wine-owned GL shared-texture transport. Host fds never cross this ABI. */
#ifndef __WINE_SHARED_TEXTURE_H
#define __WINE_SHARED_TEXTURE_H

#define WINE_SHARED_TEXTURE_VERSION 1
enum wine_shared_texture_operation
{
    WINE_SHARED_TEXTURE_EXPORT,
    WINE_SHARED_TEXTURE_QUERY,
    WINE_SHARED_TEXTURE_IMPORT,
    WINE_SHARED_TEXTURE_RELEASE,
};

struct wine_shared_texture_desc
{
    UINT width, height, format, bind_flags, misc_flags;
};

struct wine_shared_texture
{
    UINT version, texture, resource, reserved;
    ULONGLONG handle;
    struct wine_shared_texture_desc desc;
};

NTSTATUS WINAPI __wine_gl_shared_texture( UINT operation, struct wine_shared_texture *params );

#endif
