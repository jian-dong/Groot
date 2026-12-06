#ifndef REPLAY_LOG_H
#define REPLAY_LOG_H

#include <array>

#include "runtime_tree.h"

class QIODevice;

namespace Replay {

constexpr int V4TransitionBytes = 9;
constexpr size_t StatusCount = 5;

struct Node {
  int subtree;
  int index;
  int uid;
  QString instanceName;
  QString registrationId;
  NodeStatus initialStatus;
  std::vector<int> transitionRows;
};

struct Transition {
  qint64 timeUsec;
  int node;
  NodeStatus previous;
  NodeStatus status;
};

struct NodeState {
  int index;
  NodeStatus previous;
  NodeStatus current;
};

struct Log {
  std::vector<RuntimeSubtree> subtrees;
  std::vector<Node> nodes;
  std::vector<Transition> transitions;
  std::unordered_map<int, QString> annotations;
  qint64 epochUsec = 0;
};

struct DatabaseSession {
  qint64 id;
  QString date;
};

struct NodeStats {
  qint64 runningUsec = 0;
  std::array<int, StatusCount> statusCounts{};
};

QByteArray fileHeader(const QByteArray& xml, qint64 epochUsec);
Log read(const QByteArray& content);
std::vector<DatabaseSession> databaseSessions(const QString& path);
Log readDatabase(const QString& path, qint64 sessionId);
std::vector<NodeStats> profile(const Log& log, qint64 fromUsec,
                               qint64 throughUsec);
bool writeQueryJson(QIODevice& output, const Log& log,
                    const std::vector<int>& rows);

}  // namespace Replay

#endif  // REPLAY_LOG_H
