/*
 * Subscription storage for WinRT events with an IInspectable argument.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#ifndef __WINE_WINRT_EVENT_H
#define __WINE_WINRT_EVENT_H

#include "wine/list.h"

struct winrt_event_source
{
    SRWLOCK lock;
    INT64 next_token;
};

struct winrt_event_handler
{
    struct list entry;
    EventRegistrationToken token;
    IEventHandler_IInspectable *handler;
};

/* Each event owns a list. All events on the same object share the token
 * sequence, so removing a token from the wrong event cannot affect it.
 * Never invoke foreign COM methods with the source locked. */
static inline HRESULT winrt_event_add( struct winrt_event_source *source, struct list *handlers,
        IEventHandler_IInspectable *handler, EventRegistrationToken *token )
{
    struct winrt_event_handler *entry;

    if (!token) return E_POINTER;
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    if (!(entry = malloc( sizeof(*entry) ))) return E_OUTOFMEMORY;

    IEventHandler_IInspectable_AddRef( handler );
    entry->handler = handler;
    AcquireSRWLockExclusive( &source->lock );
    entry->token.value = ++source->next_token;
    *token = entry->token;
    list_add_tail( handlers, &entry->entry );
    ReleaseSRWLockExclusive( &source->lock );
    return S_OK;
}

static inline HRESULT winrt_event_remove( struct winrt_event_source *source, struct list *handlers,
        EventRegistrationToken token )
{
    struct winrt_event_handler *entry;

    AcquireSRWLockExclusive( &source->lock );
    LIST_FOR_EACH_ENTRY( entry, handlers, struct winrt_event_handler, entry )
    {
        if (entry->token.value != token.value) continue;
        list_remove( &entry->entry );
        ReleaseSRWLockExclusive( &source->lock );
        IEventHandler_IInspectable_Release( entry->handler );
        free( entry );
        return S_OK;
    }
    ReleaseSRWLockExclusive( &source->lock );
    return S_OK;
}

#endif
