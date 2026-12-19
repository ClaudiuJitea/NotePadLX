// JSON Viewer (NPP-JSONViewer/JSON-Viewer), ported to NotePadLX. MIT License (see LICENSE).
// NPLX: upstream TreeHandler.h without Windows.h: HTREEITEM is an opaque node of the panel's tree.
#pragma once

#include <string>

#include "JsonNode.h"

using HTREEITEM = void*;

class TreeHandler
{
public:
    virtual ~TreeHandler() = default;

    virtual HTREEITEM InsertToTree(HTREEITEM parent, const std::string& text)                      = 0;
    virtual HTREEITEM InsertToTree(HTREEITEM parent, const std::string& text, const Position& pos) = 0;
    virtual void      AppendNodeCount(HTREEITEM node, unsigned elementCount, bool bArray)          = 0;
};
