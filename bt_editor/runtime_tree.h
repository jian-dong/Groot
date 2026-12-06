#ifndef RUNTIME_TREE_H
#define RUNTIME_TREE_H

#include "bt_editor_base.h"

struct RuntimeNodeLocation
{
    QString tree;
    int index;
};

struct RuntimeSubtree
{
    QString name;
    QString blackboard;
    AbsBehaviorTree tree;
};

struct RuntimeTree
{
    std::vector<RuntimeSubtree> subtrees;
    std::unordered_map<int, RuntimeNodeLocation> nodes_by_uid;
    QString library_version;
};

// Parse the instance XML emitted by Groot2Publisher and FileLogger2.
// Each scene includes its synthetic Root at index 0. Publisher UIDs only
// refer to the real nodes at indices 1 and above.
RuntimeTree parseRuntimeTree(const QByteArray& xml);
RuntimeTree parseLegacyRuntimeTree(const char* data, size_t size);

#endif
