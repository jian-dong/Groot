#ifndef BTLOG_CODEC_H
#define BTLOG_CODEC_H

#include <behaviortree_cpp/basic_types.h>

#include <QByteArray>
#include <QByteArrayView>
#include <functional>

namespace BtLog {

struct Header {
  QByteArrayView treeXml;
  qint64 epochUsec;
  QByteArrayView records;
};

// The returned views borrow the file contents.
Header readHeader(QByteArrayView file);
QByteArray writeHeader(QByteArrayView treeXml, qint64 epochUsec);

struct Transition {
  qint64 timeUsec;
  quint16 uid;
  BT::NodeStatus status;
};

// A checked view of the records shared by FileLogger2 and Groot2Publisher.
class Transitions {
 public:
  explicit Transitions(QByteArrayView records);
  qsizetype size() const;
  void visit(const std::function<bool(quint16)>& knownUid,
             const std::function<void(Transition)>& consume = {}) const;

 private:
  QByteArrayView _records;
};

}  // namespace BtLog

#endif  // BTLOG_CODEC_H
