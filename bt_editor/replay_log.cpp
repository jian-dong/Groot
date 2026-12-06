#include "replay_log.h"

#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>
#include <sqlite3.h>

namespace Replay
{
bool writeQueryJson(QIODevice& output, const Log& log, const std::vector<int>& rows)
{
    const QJsonObject header{
        {QStringLiteral("schema"), QStringLiteral("bt-workbench.transition-query/1")},
        {QStringLiteral("recording_epoch_usec"), log.epochUsec == 0 ? QJsonValue() : QJsonValue(log.epochUsec)},
        {QStringLiteral("transition_count"), static_cast<qint64>(rows.size())},
    };
    auto buffer = QJsonDocument(header).toJson(QJsonDocument::Compact);
    buffer.chop(1);
    buffer += ",\"transitions\":[";
    bool first = true;
    for (const int row : rows)
    {
        const auto& transition = log.transitions.at(row);
        const auto& node = log.nodes.at(transition.node);
        QJsonObject entry{
            {QStringLiteral("log_row"), row},
            {QStringLiteral("time_usec"), transition.timeUsec},
            {QStringLiteral("tree_instance"), log.subtrees.at(node.subtree).name},
            {QStringLiteral("node_name"), node.instanceName},
            {QStringLiteral("registration_id"), node.registrationId},
            {QStringLiteral("uid"), node.uid},
            {QStringLiteral("previous"), QString::fromStdString(BT::toStr(transition.previous))},
            {QStringLiteral("status"), QString::fromStdString(BT::toStr(transition.status))},
        };
        const auto annotation = log.annotations.find(row);
        if (annotation != log.annotations.end())
        {
            entry.insert(QStringLiteral("annotation"), annotation->second);
        }
        buffer += first ? "\n" : ",\n";
        first = false;
        buffer += QJsonDocument(entry).toJson(QJsonDocument::Compact);
        if (buffer.size() >= 128 * 1024)
        {
            if (output.write(buffer) != buffer.size())
            {
                return false;
            }
            buffer.clear();
        }
    }
    buffer += "\n]}\n";
    return output.write(buffer) == buffer.size();
}

namespace
{

constexpr char FileMagic[] = "BTCPP4-FileLogger2";
constexpr int MagicBytes = sizeof(FileMagic) - 1;
constexpr int ProtocolVersion = 1;
constexpr int LegacyTransitionBytes = 12;

NodeStatus decodeStatus(quint8 value, quint8 greatest)
{
    if (value > greatest)
    {
        throw std::runtime_error("The log contains an unknown node status");
    }
    return static_cast<NodeStatus>(value);
}

std::unordered_map<int, int> adoptTree(Log& log, RuntimeTree tree)
{
    log.subtrees = std::move(tree.subtrees);
    std::map<QString, int> offsets;
    for (int subtree = 0; subtree < static_cast<int>(log.subtrees.size()); ++subtree)
    {
        const auto& instance = log.subtrees[subtree];
        offsets.emplace(instance.name, static_cast<int>(log.nodes.size()));
        for (int index = 1; index < static_cast<int>(instance.tree.nodesCount()); ++index)
        {
            const auto* node = instance.tree.node(index);
            log.nodes.push_back({subtree, index, 0, node->instance_name,
                                 node->model.registration_ID, node->status, {}});
        }
    }
    std::unordered_map<int, int> nodeByUid;
    for (const auto& [uid, location] : tree.nodes_by_uid)
    {
        const int node = offsets.at(location.tree) + location.index - 1;
        log.nodes.at(node).uid = uid;
        nodeByUid.emplace(uid, node);
    }
    return nodeByUid;
}

void indexTransitions(Log& log, bool inferPreviousStatus)
{
    for (int row = 0; row < static_cast<int>(log.transitions.size()); ++row)
    {
        auto& transition = log.transitions[row];
        auto& node = log.nodes[transition.node];
        if (inferPreviousStatus)
        {
            transition.previous = node.transitionRows.empty() ? node.initialStatus
                                : log.transitions[node.transitionRows.back()].status;
        }
        node.transitionRows.push_back(row);
    }
}

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

[[noreturn]] void databaseError(sqlite3* database)
{
    throw std::runtime_error(std::string("Execution log database: ") + sqlite3_errmsg(database));
}

Database openDatabase(const QString& path)
{
    sqlite3* handle = nullptr;
    const int result = sqlite3_open_v2(path.toUtf8().constData(), &handle, SQLITE_OPEN_READONLY, nullptr);
    Database database(handle, &sqlite3_close);
    if (!database)
    {
        throw std::runtime_error("Could not allocate a connection to the execution log database");
    }
    if (result != SQLITE_OK)
    {
        databaseError(database.get());
    }
    sqlite3_busy_timeout(database.get(), 250);
    return database;
}

Statement prepare(const Database& database, const char* sql)
{
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database.get(), sql, -1, &statement, nullptr) != SQLITE_OK)
    {
        databaseError(database.get());
    }
    return Statement(statement, &sqlite3_finalize);
}

bool next(const Statement& statement)
{
    const auto result = sqlite3_step(statement.get());
    if (result != SQLITE_ROW && result != SQLITE_DONE)
    {
        databaseError(sqlite3_db_handle(statement.get()));
    }
    return result == SQLITE_ROW;
}

QByteArray columnText(const Statement& statement, int column)
{
    const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(statement.get(), column));
    return QByteArray(data, sqlite3_column_bytes(statement.get(), column));
}

void bindSession(const Statement& statement, qint64 session)
{
    if (sqlite3_bind_int64(statement.get(), 1, session) != SQLITE_OK)
    {
        databaseError(sqlite3_db_handle(statement.get()));
    }
}

} // namespace

QByteArray fileHeader(const QByteArray& xml, qint64 epochUsec)
{
    if (xml.isEmpty() || xml.size() > std::numeric_limits<qint32>::max())
    {
        return {};
    }
    QByteArray header(FileMagic, MagicBytes);
    header.append(static_cast<char>(ProtocolVersion));
    char length[sizeof(qint32)];
    qToLittleEndian<qint32>(xml.size(), length);
    header.append(length, sizeof(length));
    header.append(xml);

    char time[sizeof(qint64)];
    qToLittleEndian<qint64>(epochUsec, time);
    header.append(time, sizeof(time));
    return header;
}

Log read(const QByteArray& content)
{
    Log log;
    const auto size = content.size();
    constexpr int LengthBytes = sizeof(qint32);
    constexpr int TimeBytes = sizeof(qint64);
    constexpr int V4LengthOffset = MagicBytes + 1;
    const bool version4 = content.startsWith(FileMagic);
    const char* data = content.constData();
    qsizetype offset = 0;
    const int transitionBytes = version4 ? V4TransitionBytes : LegacyTransitionBytes;
    std::unordered_map<int, int> nodesByUid;

    if (version4)
    {
        if (size < V4LengthOffset + LengthBytes + TimeBytes)
        {
            throw std::runtime_error("The .btlog header is truncated");
        }
        if (data[MagicBytes] != ProtocolVersion)
        {
            throw std::runtime_error("This .btlog protocol version is unsupported");
        }
        const qint32 xmlSize = qFromLittleEndian<qint32>(data + V4LengthOffset);
        const auto xmlStart = V4LengthOffset + LengthBytes;
        if (xmlSize <= 0 || xmlSize > size - xmlStart - TimeBytes)
        {
            throw std::runtime_error("The .btlog XML length does not match the file size");
        }
        nodesByUid = adoptTree(log, parseRuntimeTree(QByteArray::fromRawData(data + xmlStart, xmlSize)));
        offset = static_cast<qsizetype>(xmlStart) + xmlSize;
        log.epochUsec = qFromLittleEndian<qint64>(data + offset);
        offset += TimeBytes;
    }
    else
    {
        if (size < LengthBytes)
        {
            throw std::runtime_error("The log is empty or truncated");
        }
        const quint32 headerSize = qFromLittleEndian<quint32>(data);
        if (headerSize == 0 || headerSize >= std::numeric_limits<qint32>::max() ||
            headerSize > static_cast<quint64>(size - LengthBytes))
        {
            throw std::runtime_error("The legacy tree header length does not match the file size");
        }
        nodesByUid = adoptTree(log, parseLegacyRuntimeTree(data + LengthBytes, headerSize));
        offset = LengthBytes + static_cast<qsizetype>(headerSize);
    }

    if ((size - offset) % transitionBytes != 0)
    {
        throw std::runtime_error("The log ends with an incomplete transition");
    }
    const auto transitionCount = (size - offset) / transitionBytes;
    if (transitionCount > std::numeric_limits<int>::max())
    {
        throw std::runtime_error("The log contains too many transitions for the replay timeline");
    }
    log.transitions.reserve(static_cast<size_t>(transitionCount));
    for (; offset < size; offset += transitionBytes)
    {
        const char* record = data + offset;
        qint64 usec = 0;
        const int uid = qFromLittleEndian<quint16>(record + (version4 ? 6 : 8));
        const auto node = nodesByUid.find(uid);
        if (node == nodesByUid.end())
        {
            throw std::runtime_error("A transition refers to an unknown node ID");
        }
        NodeStatus previous = NodeStatus::IDLE;
        if (version4)
        {
            // FileLogger2 packs a 48-bit relative microsecond value into the first six bytes.
            usec = qFromLittleEndian<quint32>(record) +
                   (static_cast<qint64>(qFromLittleEndian<quint16>(record + 4)) << 32);
        }
        else
        {
            const auto fractionalUsec = qFromLittleEndian<quint32>(record + 4);
            if (fractionalUsec >= 1000000)
            {
                throw std::runtime_error("A legacy transition has an invalid timestamp");
            }
            usec = static_cast<qint64>(qFromLittleEndian<quint32>(record)) * 1000000 + fractionalUsec;
            previous = decodeStatus(record[10], static_cast<quint8>(NodeStatus::FAILURE));
        }
        const auto status = decodeStatus(record[transitionBytes - 1],
            static_cast<quint8>(version4 ? NodeStatus::SKIPPED : NodeStatus::FAILURE));
        log.transitions.push_back({usec, node->second, previous, status});
    }

    const auto byTime = [](const Transition& a, const Transition& b) { return a.timeUsec < b.timeUsec; };
    if (!std::is_sorted(log.transitions.cbegin(), log.transitions.cend(), byTime))
    {
        std::stable_sort(log.transitions.begin(), log.transitions.end(), byTime);
    }
    if (!version4 && !log.transitions.empty())
    {
        log.epochUsec = log.transitions.front().timeUsec;
    }
    if (!version4)
    {
        for (auto& transition : log.transitions)
        {
            transition.timeUsec -= log.epochUsec;
        }
    }
    indexTransitions(log, version4);
    return log;
}

std::vector<DatabaseSession> databaseSessions(const QString& path)
{
    const auto database = openDatabase(path);
    const auto sessions = prepare(database,
        "SELECT session_id, date FROM Definitions ORDER BY session_id DESC");
    std::vector<DatabaseSession> result;
    while (next(sessions))
    {
        const auto id = sqlite3_column_int64(sessions.get(), 0);
        result.push_back({id, QString::fromUtf8(columnText(sessions, 1))});
    }
    if (result.empty())
    {
        throw std::runtime_error("The execution log database contains no recording sessions");
    }
    return result;
}

Log readDatabase(const QString& path, qint64 sessionId)
{
    const auto database = openDatabase(path);
    if (sqlite3_exec(database.get(), "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK)
    {
        databaseError(database.get());
    }
    const auto definition = prepare(database, "SELECT xml_tree FROM Definitions WHERE session_id = ?1");
    bindSession(definition, sessionId);
    if (!next(definition))
    {
        throw std::runtime_error("The selected recording session could not be found");
    }

    Log log;
    const auto nodesByUid = adoptTree(log, parseRuntimeTree(columnText(definition, 0)));
    bool hasNodeUid = false;
    bool hasExtraData = false;
    const auto columns = prepare(database, "PRAGMA table_info(Transitions)");
    while (next(columns))
    {
        const auto name = columnText(columns, 1).toLower();
        hasNodeUid |= name == "node_uid";
        hasExtraData |= name == "extra_data";
    }
    // Older v4 databases used `uid` and did not store an annotation column.
    const auto sql = QByteArray("SELECT timestamp, ") + (hasNodeUid ? "node_uid" : "uid") +
        ", state, " + (hasExtraData ? "extra_data" : "NULL") +
        " FROM Transitions WHERE session_id = ?1 ORDER BY timestamp";
    const auto transitions = prepare(database, sql.constData());
    bindSession(transitions, sessionId);
    while (next(transitions))
    {
        if (log.transitions.size() == static_cast<size_t>(std::numeric_limits<int>::max()))
        {
            throw std::runtime_error("The log contains too many transitions for the replay timeline");
        }
        if (sqlite3_column_type(transitions.get(), 0) != SQLITE_INTEGER ||
            sqlite3_column_type(transitions.get(), 1) != SQLITE_INTEGER ||
            sqlite3_column_type(transitions.get(), 2) != SQLITE_INTEGER)
        {
            throw std::runtime_error("The database contains an incomplete transition");
        }
        const auto time = sqlite3_column_int64(transitions.get(), 0);
        const auto uid = sqlite3_column_int64(transitions.get(), 1);
        const auto status = sqlite3_column_int64(transitions.get(), 2);
        if (time < 0 || uid < 0 || uid > std::numeric_limits<quint16>::max() ||
            status < 0 || status > static_cast<int>(NodeStatus::SKIPPED))
        {
            throw std::runtime_error("The database contains an invalid transition");
        }
        const auto node = nodesByUid.find(static_cast<int>(uid));
        if (node == nodesByUid.end())
        {
            throw std::runtime_error("A transition refers to an unknown node ID");
        }
        if (log.transitions.empty())
        {
            log.epochUsec = time;
        }
        if (hasExtraData)
        {
            const auto text = columnText(transitions, 3);
            if (!text.isEmpty())
            {
                log.annotations.emplace(static_cast<int>(log.transitions.size()), QString::fromUtf8(text));
            }
        }
        log.transitions.push_back({time - log.epochUsec, node->second, NodeStatus::IDLE,
                                   static_cast<NodeStatus>(status)});
    }
    indexTransitions(log, true);
    return log;
}

std::vector<NodeStats> profile(const Log& log, qint64 fromUsec, qint64 throughUsec)
{
    std::vector<NodeStats> stats(log.nodes.size());
    if (log.transitions.empty())
    {
        return stats;
    }
    throughUsec = std::min(throughUsec, log.transitions.back().timeUsec);
    fromUsec = std::max(qint64{0}, fromUsec);
    if (throughUsec < fromUsec)
    {
        return stats;
    }

    for (size_t nodeIndex = 0; nodeIndex < log.nodes.size(); ++nodeIndex)
    {
        const auto& node = log.nodes[nodeIndex];
        const auto& rows = node.transitionRows;
        auto& entry = stats[nodeIndex];
        auto event = std::lower_bound(rows.begin(), rows.end(), fromUsec,
            [&log](int row, qint64 usec) { return log.transitions[row].timeUsec < usec; });
        auto status = event == rows.begin() ? node.initialStatus
                                           : log.transitions[*std::prev(event)].status;
        qint64 cursor = fromUsec;
        for (; event != rows.end(); ++event)
        {
            const auto& transition = log.transitions[*event];
            if (transition.timeUsec > throughUsec)
            {
                break;
            }
            if (status == NodeStatus::RUNNING)
            {
                entry.runningUsec += transition.timeUsec - cursor;
            }
            cursor = transition.timeUsec;
            status = transition.status;
            ++entry.statusCounts[static_cast<size_t>(status)];
        }
        if (status == NodeStatus::RUNNING)
        {
            entry.runningUsec += throughUsec - cursor;
        }
    }
    return stats;
}

} // namespace Replay
