#include "btlog_codec.h"

#include <QtEndian>
#include <limits>
#include <stdexcept>

namespace BtLog {
namespace {
constexpr char FileMagic[] = "BTCPP4-FileLogger2";
constexpr char ProtocolVersion = 1;
constexpr qsizetype MagicBytes = sizeof(FileMagic) - 1;
constexpr qsizetype LengthOffset = MagicBytes + 1;
constexpr qsizetype XmlOffset = LengthOffset + sizeof(qint32);
constexpr qsizetype EpochBytes = sizeof(qint64);
constexpr qsizetype TimeBytes = 6;
constexpr qsizetype StatusOffset = TimeBytes + sizeof(quint16);
constexpr qsizetype RecordBytes = StatusOffset + 1;
}  // namespace

Header readHeader(QByteArrayView file) {
  if (!file.startsWith(FileMagic)) {
    throw std::runtime_error("Expected a BehaviorTree.CPP FileLogger2 .btlog");
  }
  if (file.size() < XmlOffset + EpochBytes) {
    throw std::runtime_error("The .btlog header is truncated");
  }
  if (file[MagicBytes] != ProtocolVersion) {
    throw std::runtime_error("This .btlog protocol version is unsupported");
  }
  const auto xmlSize = qFromLittleEndian<qint32>(file.data() + LengthOffset);
  if (xmlSize <= 0 || xmlSize > file.size() - XmlOffset - EpochBytes) {
    throw std::runtime_error(
        "The .btlog XML length does not match the file size");
  }
  const auto epochOffset = XmlOffset + xmlSize;
  return {file.sliced(XmlOffset, xmlSize),
          qFromLittleEndian<qint64>(file.data() + epochOffset),
          file.sliced(epochOffset + EpochBytes)};
}

QByteArray writeHeader(QByteArrayView treeXml, qint64 epochUsec) {
  if (treeXml.isEmpty() ||
      treeXml.size() > std::numeric_limits<qint32>::max()) {
    return {};
  }
  QByteArray header(FileMagic, MagicBytes);
  header.append(ProtocolVersion);
  char length[sizeof(qint32)];
  qToLittleEndian<qint32>(treeXml.size(), length);
  header.append(length, sizeof(length));
  header.append(treeXml.data(), treeXml.size());

  char time[EpochBytes];
  qToLittleEndian<qint64>(epochUsec, time);
  header.append(time, EpochBytes);
  return header;
}

Transitions::Transitions(QByteArrayView records) : _records(records) {
  if (records.size() % RecordBytes != 0) {
    throw std::runtime_error("The log ends with an incomplete transition");
  }
}

qsizetype Transitions::size() const { return _records.size() / RecordBytes; }

void Transitions::visit(const std::function<bool(quint16)>& knownUid,
                        const std::function<void(Transition)>& consume) const {
  for (qsizetype offset = 0; offset < _records.size(); offset += RecordBytes) {
    const auto* record = _records.data() + offset;
    const auto uid = qFromLittleEndian<quint16>(record + TimeBytes);
    if (!knownUid(uid)) {
      throw std::runtime_error("A transition refers to an unknown node ID");
    }
    const auto status = static_cast<quint8>(record[StatusOffset]);
    if (status > static_cast<quint8>(BT::NodeStatus::SKIPPED)) {
      throw std::runtime_error("The log contains an unknown node status");
    }
    if (consume) {
      const auto usec =
          qFromLittleEndian<quint32>(record) +
          (static_cast<qint64>(qFromLittleEndian<quint16>(record + 4)) << 32);
      consume({usec, uid, static_cast<BT::NodeStatus>(status)});
    }
  }
}

}  // namespace BtLog
