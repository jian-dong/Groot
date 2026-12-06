#include "sidepanel_replay.h"
#include "ui_sidepanel_replay.h"

#include "mainwindow.h"

#include <QBitArray>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLocale>
#include <QMessageBox>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <set>

namespace
{

QString statusName(NodeStatus status)
{
    return QString::fromStdString(BT::toStr(status));
}

QColor statusColor(NodeStatus status)
{
    switch (status)
    {
    case NodeStatus::SUCCESS: return QColor(170, 223, 175);
    case NodeStatus::FAILURE: return QColor(245, 180, 179);
    case NodeStatus::RUNNING: return QColor(245, 202, 132);
    case NodeStatus::SKIPPED: return QColor(188, 203, 238);
    case NodeStatus::IDLE: return QColor(223, 225, 228);
    }
    return {};
}

qint64 usec(double seconds)
{
    const double microseconds = seconds * 1000000.0;
    return microseconds >= static_cast<double>(std::numeric_limits<qint64>::max())
        ? std::numeric_limits<qint64>::max() : std::llround(microseconds);
}

struct ReplayFileResult
{
    std::optional<Replay::Log> log;
    std::vector<Replay::DatabaseSession> sessions;
    QString error;
};

ReplayFileResult readLogFile(const QString& path, std::optional<qint64> session = std::nullopt)
{
    ReplayFileResult result;
    try
    {
        if (session)
        {
            result.log = Replay::readDatabase(path, *session);
            return result;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
        {
            result.error = file.errorString();
            return result;
        }
        if (file.peek(16) == QByteArray("SQLite format 3\0", 16))
        {
            file.close();
            result.sessions = Replay::databaseSessions(path);
            if (result.sessions.size() == 1)
            {
                result.log = Replay::readDatabase(path, result.sessions.front().id);
                result.sessions.clear();
            }
        }
        else
        {
            const auto content = file.readAll();
            if (file.error() != QFileDevice::NoError)
            {
                result.error = file.errorString();
            }
            else if (content.size() != file.size())
            {
                result.error = QCoreApplication::translate("SidepanelReplay", "The file changed while it was being read.");
            }
            else
            {
                result.log = Replay::read(content);
            }
        }
    }
    catch (const std::exception& exception)
    {
        result.error = QString::fromUtf8(exception.what());
    }
    return result;
}

std::optional<qint64> chooseLogSession(QWidget* parent, const std::vector<Replay::DatabaseSession>& sessions)
{
    QStringList labels;
    for (const auto& entry : sessions)
    {
        labels << QCoreApplication::translate("SidepanelReplay", "Session %1 · %2").arg(entry.id).arg(entry.date);
    }
    bool accepted = false;
    const auto selected = QInputDialog::getItem(parent,
        QCoreApplication::translate("SidepanelReplay", "Execution log sessions"),
        QCoreApplication::translate("SidepanelReplay", "Recording"), labels, 0, false, &accepted);
    const auto index = labels.indexOf(selected);
    if (!accepted || index < 0)
    {
        return std::nullopt;
    }
    return sessions.at(index).id;
}

} // namespace

class ReplayTransitionModel : public QAbstractTableModel
{
public:
    ReplayTransitionModel(Replay::Log& log, QObject* parent)
        : QAbstractTableModel(parent), _log(log)
    {}

    void replace(Replay::Log log)
    {
        beginResetModel();
        _log = std::move(log);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(_log.transitions.size());
    }

    int columnCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : 4;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        {
            return {};
        }
        switch (section)
        {
        case 0: return SidepanelReplay::tr("Time (s)");
        case 1: return SidepanelReplay::tr("Node");
        case 2: return SidepanelReplay::tr("Previous");
        case 3: return SidepanelReplay::tr("Status");
        }
        return {};
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= rowCount())
        {
            return {};
        }

        const auto& transition = _log.transitions[index.row()];
        const auto& node = _log.nodes[transition.node];
        switch (index.column())
        {
        case 0:
            if (role == Qt::DisplayRole)
            {
                return QString::number(transition.timeUsec / 1000000.0, 'f', 6);
            }
            if (role == Qt::ToolTipRole &&
                _log.epochUsec <= std::numeric_limits<qint64>::max() - transition.timeUsec)
            {
                return SidepanelReplay::tr("Source timestamp (µs): %1")
                    .arg(_log.epochUsec + transition.timeUsec);
            }
            break;
        case 1:
            if (role == Qt::DisplayRole)
            {
                return node.instanceName;
            }
            if (role == Qt::ToolTipRole)
            {
                auto text = SidepanelReplay::tr("%1 / %2 (%3, UID %4)")
                    .arg(_log.subtrees[node.subtree].name, node.instanceName, node.registrationId)
                    .arg(node.uid);
                const auto annotation = _log.annotations.find(index.row());
                if (annotation != _log.annotations.end())
                {
                    text += QStringLiteral("\n") + annotation->second;
                }
                return QStringLiteral("<qt>%1</qt>").arg(text.toHtmlEscaped().replace("\n", "<br>"));
            }
            break;
        case 2:
        case 3: {
            const auto status = index.column() == 2 ? transition.previous : transition.status;
            if (role == Qt::DisplayRole)
            {
                return statusName(status);
            }
            if (role == Qt::BackgroundRole)
            {
                return statusColor(status);
            }
            if (role == Qt::ForegroundRole)
            {
                return QColor(Qt::black);
            }
            break;
        }
        }
        return {};
    }

private:
    Replay::Log& _log;
};

class ReplayTransitionFilter : public QSortFilterProxyModel
{
public:
    ReplayTransitionFilter(const Replay::Log& log, QObject* parent)
        : QSortFilterProxyModel(parent), _log(log)
    {}

    void setFilter(QString include, QString exclude, qint64 from, qint64 through)
    {
        _from = from;
        _through = through;
        if (include != _include || exclude != _exclude ||
            (hasNodeFilter() && _matchingNodes.size() != static_cast<int>(_log.nodes.size())))
        {
            _include = std::move(include);
            _exclude = std::move(exclude);
            _matchingNodes.clear();
            if (hasNodeFilter())
            {
                _matchingNodes.resize(static_cast<int>(_log.nodes.size()));
                for (int i = 0; i < _matchingNodes.size(); ++i)
                {
                    _matchingNodes.setBit(i, matchesNode(_log.nodes[i]));
                }
            }
        }
        invalidateFilter();
    }

    void clearNodeMatches()
    {
        _matchingNodes.clear();
    }

    bool matchesNode(const Replay::Node& node) const
    {
        auto contains = [&node](const QString& text) {
            return node.instanceName.contains(text, Qt::CaseInsensitive) ||
                   node.registrationId.contains(text, Qt::CaseInsensitive);
        };
        return (_include.isEmpty() || contains(_include)) &&
               (_exclude.isEmpty() || !contains(_exclude));
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex&) const override
    {
        const auto& transition = _log.transitions[row];
        if (transition.timeUsec < _from || transition.timeUsec > _through)
        {
            return false;
        }
        return !hasNodeFilter() || (_matchingNodes.isEmpty() ? matchesNode(_log.nodes[transition.node])
                                                            : _matchingNodes.testBit(transition.node));
    }

private:
    bool hasNodeFilter() const { return !_include.isEmpty() || !_exclude.isEmpty(); }

    const Replay::Log& _log;
    QBitArray _matchingNodes;
    QString _include;
    QString _exclude;
    qint64 _from = 0;
    qint64 _through = 0;
};

SidepanelReplay::SidepanelReplay(QWidget* parent)
    : QFrame(parent),
      ui(new Ui::SidepanelReplay),
      _tableModel(new ReplayTransitionModel(_log, this)),
      _filter(new ReplayTransitionFilter(_log, this)),
      _playTimer(new QTimer(this))
{
    ui->setupUi(this);

    _filter->setSourceModel(_tableModel);
    connect(_tableModel, &QAbstractItemModel::modelAboutToBeReset,
            _filter, &ReplayTransitionFilter::clearNodeMatches);
    ui->tableView->setModel(_filter);
    ui->tableView->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    ui->tableView->setColumnWidth(0, 94);
    ui->tableView->setColumnWidth(2, 74);
    ui->tableView->setColumnWidth(3, 74);
    connect(ui->tableView->selectionModel(), &QItemSelectionModel::currentRowChanged,
            this, [this](const QModelIndex& index) {
        if (index.isValid() && !ui->pushButtonPlay->isChecked())
        {
            seek(_filter->mapToSource(index).row(), true);
        }
    });
    connect(ui->tableView, &QTableView::clicked, this, [this](const QModelIndex& index) {
        if (!ui->pushButtonPlay->isChecked())
        {
            seek(_filter->mapToSource(index).row(), true);
        }
    });
    connect(ui->lineEditFilter, &QLineEdit::textChanged, this, &SidepanelReplay::updateFilter);
    connect(ui->lineEditExclude, &QLineEdit::textChanged, this, &SidepanelReplay::updateFilter);
    connect(ui->timeFrom, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, &SidepanelReplay::updateFilter);
    connect(ui->timeThrough, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, &SidepanelReplay::updateFilter);
    for (double rate : {0.25, 0.5, 1.0, 2.0, 4.0, 8.0})
    {
        ui->playSpeed->addItem(tr("%1×").arg(QLocale().toString(rate)), rate);
    }
    ui->playSpeed->setCurrentIndex(2);
    connect(ui->playSpeed, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &SidepanelReplay::onSpeedChanged);
    connect(ui->profileButton, &QPushButton::clicked, this, &SidepanelReplay::showProfile);
    connect(ui->exportButton, &QPushButton::clicked, this, &SidepanelReplay::exportFilteredTransitions);
    connect(ui->timelineRangeButton, &QPushButton::clicked, this, &SidepanelReplay::chooseTimelineRange);
    connect(ui->timelineZoomIn, &QToolButton::clicked, this, [this] { zoomTimeline(true); });
    connect(ui->timelineZoomOut, &QToolButton::clicked, this, [this] { zoomTimeline(false); });
    connect(ui->timelineResetButton, &QPushButton::clicked, this, [this] {
        if (!_log.transitions.empty() && setTimelineWindow(0, _log.transitions.back().timeUsec))
        {
            seekWithinTimeline();
        }
    });

    _playTimer->setInterval(16);
    _playTimer->setTimerType(Qt::PreciseTimer);
    connect(_playTimer, &QTimer::timeout, this, &SidepanelReplay::onPlayUpdate);
    resetTimeline();
}

SidepanelReplay::~SidepanelReplay()
{
    _playTimer->stop();
    ui->tableView->setModel(nullptr);
    delete _filter;
    delete _tableModel;
    delete ui;
}

void SidepanelReplay::clear()
{
    ++_fileLoadRevision;
    _tableModel->replace({});
    resetTimeline();
}

void SidepanelReplay::resetTimeline()
{
    const bool loaded = !_log.nodes.empty();
    const bool hasEvents = !_log.transitions.empty();
    const auto duration = hasEvents ? _log.transitions.back().timeUsec / 1000000.0 : 0.0;
    const auto maximum = std::max(0, static_cast<int>(_log.transitions.size()) - 1);

    _playTimer->stop();
    _playClock.invalidate();
    _playStartUsec = 0.0;
    _currentRow = -1;
    _timelineFromUsec = 0;
    _timelineThroughUsec = 0;
    const QSignalBlocker blockPlay(ui->pushButtonPlay);
    const QSignalBlocker blockSlider(ui->timeSlider);
    const QSignalBlocker blockSpin(ui->spinBox);
    const QSignalBlocker blockFrom(ui->timeFrom);
    const QSignalBlocker blockThrough(ui->timeThrough);
    ui->pushButtonPlay->setChecked(false);
    ui->pushButtonPlay->setEnabled(hasEvents);
    ui->pushButtonPlay->setToolTip(tr("Play the recorded log"));
    ui->tableView->setEnabled(true);
    ui->playSpeed->setEnabled(hasEvents);
    ui->timeSlider->setRange(0, maximum);
    ui->timeSlider->setValue(0);
    ui->timeSlider->setEnabled(hasEvents);
    ui->spinBox->setRange(0, maximum);
    ui->spinBox->setValue(0);
    ui->spinBox->setEnabled(hasEvents);
    ui->timeFrom->setMaximum(duration);
    ui->timeFrom->setValue(0);
    ui->timeFrom->setEnabled(hasEvents);
    ui->timeThrough->setMaximum(duration);
    ui->timeThrough->setValue(duration);
    ui->timeThrough->setEnabled(hasEvents);
    ui->lineEditFilter->setEnabled(loaded);
    ui->lineEditExclude->setEnabled(loaded);
    ui->profileButton->setEnabled(loaded);
    ui->label->setText(tr("of %1").arg(maximum));
    updateFilter();
    if (hasEvents)
    {
        setTimelineWindow(0, _log.transitions.back().timeUsec);
        seek(0);
    }
    else
    {
        ui->timelineStartLabel->clear();
        ui->timelineEndLabel->clear();
        ui->timelineRangeButton->setEnabled(false);
        ui->timelineZoomIn->setEnabled(false);
        ui->timelineZoomOut->setEnabled(false);
        ui->timelineResetButton->setEnabled(false);
    }
}

void SidepanelReplay::on_LoadLog()
{
    if (_fileLoadInProgress)
    {
        return;
    }
    const QSettings settings;
    const auto directory = settings.value("SidepanelReplay.lastLoadDirectory", QDir::homePath()).toString();
    const auto path = QFileDialog::getOpenFileName(this, tr("Open execution log"), directory,
        tr("Execution logs (*.btlog *.fbl *.btdb *.db3);;Binary logs (*.btlog *.fbl);;"
           "SQLite logs (*.btdb *.db3)"));
    if (!path.isEmpty())
    {
        loadLogFileAsync(path, std::nullopt);
    }
}

void SidepanelReplay::loadLogFileAsync(const QString& path, std::optional<qint64> session)
{
    const auto revision = ++_fileLoadRevision;
    _fileLoadInProgress = true;
    setCursor(Qt::BusyCursor);
    using Result = std::shared_ptr<ReplayFileResult>;
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, path, revision] {
        auto result = watcher->result();
        watcher->deleteLater();
        _fileLoadInProgress = false;
        unsetCursor();
        if (revision != _fileLoadRevision)
        {
            return;
        }
        if (!result->error.isEmpty())
        {
            QMessageBox::warning(this, tr("Could not load execution log"), result->error);
        }
        else if (result->log)
        {
            displayLog(std::move(*result->log));
            QSettings().setValue("SidepanelReplay.lastLoadDirectory", QFileInfo(path).absolutePath());
        }
        else if (!result->sessions.empty())
        {
            const auto picked = chooseLogSession(this, result->sessions);
            if (picked && revision == _fileLoadRevision)
            {
                loadLogFileAsync(path, picked);
            }
        }
    });
    watcher->setFuture(QtConcurrent::run([path, session] {
        return std::make_shared<ReplayFileResult>(readLogFile(path, session));
    }));
}

bool SidepanelReplay::openLogFile(const QString& path, QString* error)
{
    if (error)
    {
        error->clear();
    }
    if (path.isEmpty())
    {
        return false;
    }
    ++_fileLoadRevision;
    auto result = readLogFile(path);
    if (!result.sessions.empty())
    {
        const auto session = chooseLogSession(this, result.sessions);
        if (!session)
        {
            return false;
        }
        result = readLogFile(path, session);
    }
    if (!result.log)
    {
        if (error)
        {
            *error = std::move(result.error);
        }
        return false;
    }
    displayLog(std::move(*result.log));
    QSettings().setValue("SidepanelReplay.lastLoadDirectory", QFileInfo(path).absolutePath());
    return true;
}

bool SidepanelReplay::loadLog(const QByteArray& content, QString* error)
{
    ++_fileLoadRevision;
    if (error)
    {
        error->clear();
    }
    Replay::Log parsed;
    try
    {
        parsed = Replay::read(content);
    }
    catch (const std::exception& exception)
    {
        if (error)
        {
            *error = QString::fromUtf8(exception.what());
        }
        return false;
    }
    displayLog(std::move(parsed));
    return true;
}

void SidepanelReplay::displayLog(Replay::Log parsed)
{
    _playTimer->stop();
    emit logAboutToLoad();
    std::set<QString> registered;
    for (const auto& subtree : parsed.subtrees)
    {
        for (const auto& node : subtree.tree.nodes())
        {
            const auto& id = node.model.registration_ID;
            if (BuiltinNodeModels().count(id) == 0 && registered.insert(id).second)
            {
                emit addNewModel(node.model);
            }
        }
    }
    for (const auto& subtree : parsed.subtrees)
    {
        emit loadBehaviorTree(subtree.tree, subtree.name);
    }
    if (auto* mainWindow = qobject_cast<MainWindow*>(window()))
    {
        mainWindow->lockEditing(true);
    }

    _tableModel->replace(std::move(parsed));
    resetTimeline();
}

void SidepanelReplay::on_spinBox_valueChanged(int value)
{
    seek(value);
}

void SidepanelReplay::on_timeSlider_valueChanged(int value)
{
    seek(value);
}

bool SidepanelReplay::setTimelineWindow(qint64 fromUsec, qint64 throughUsec)
{
    const auto& events = _log.transitions;
    if (events.empty() || fromUsec < 0 || fromUsec > throughUsec ||
        throughUsec > events.back().timeUsec)
    {
        return false;
    }
    const auto first = std::lower_bound(events.begin(), events.end(), fromUsec,
        [](const Replay::Transition& transition, qint64 time) { return transition.timeUsec < time; });
    const auto end = std::upper_bound(first, events.end(), throughUsec,
        [](qint64 time, const Replay::Transition& transition) { return time < transition.timeUsec; });
    if (first == end)
    {
        return false;
    }

    _timelineFromUsec = fromUsec;
    _timelineThroughUsec = throughUsec;
    const auto width = throughUsec - fromUsec;
    const auto fullWidth = events.back().timeUsec;
    const QSignalBlocker blockSlider(ui->timeSlider);
    ui->timeSlider->setRange(static_cast<int>(first - events.begin()),
                             static_cast<int>(end - events.begin()) - 1);
    ui->timeSlider->setValue(std::clamp(_currentRow, ui->timeSlider->minimum(), ui->timeSlider->maximum()));
    ui->timelineRangeButton->setEnabled(fullWidth > 0);
    ui->timelineZoomIn->setEnabled(width > 1);
    ui->timelineZoomOut->setEnabled(width < fullWidth);
    ui->timelineResetButton->setEnabled(width < fullWidth);
    auto label = [this](qint64 time) {
        return tr("%1 s").arg(QLocale().toString(time / 1000000.0, 'f', 6));
    };
    ui->timelineStartLabel->setText(label(fromUsec));
    ui->timelineEndLabel->setText(label(throughUsec));
    return true;
}

void SidepanelReplay::seekWithinTimeline()
{
    ui->pushButtonPlay->setChecked(false);
    seek(std::clamp(_currentRow, ui->timeSlider->minimum(), ui->timeSlider->maximum()));
}

void SidepanelReplay::chooseTimelineRange()
{
    const auto& events = _log.transitions;
    if (events.empty())
    {
        return;
    }
    ui->pushButtonPlay->setChecked(false);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Timeline range"));
    auto* layout = new QFormLayout(&dialog);
    auto addBound = [&](const QString& label, const QString& name, qint64 position) {
        auto* field = new QDoubleSpinBox(&dialog);
        field->setObjectName(name);
        field->setDecimals(6);
        field->setSuffix(tr(" s"));
        field->setMaximum(events.back().timeUsec / 1000000.0);
        field->setValue(position / 1000000.0);
        layout->addRow(label, field);
        return field;
    };
    auto* from = addBound(tr("From"), QStringLiteral("timelineFrom"), _timelineFromUsec);
    auto* through = addBound(tr("Through"), QStringLiteral("timelineThrough"), _timelineThroughUsec);
    auto* status = new QLabel(tr("Playback and seeking use this range. The transition filter stays unchanged."), &dialog);
    status->setWordWrap(true);
    layout->addRow(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (setTimelineWindow(usec(from->value()), usec(through->value())))
        {
            dialog.accept();
        }
        else
        {
            status->setText(tr("Choose an ordered range containing at least one transition."));
        }
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(_tableModel, &QAbstractItemModel::modelAboutToBeReset, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted)
    {
        seekWithinTimeline();
    }
}

void SidepanelReplay::zoomTimeline(bool zoomIn)
{
    const auto& events = _log.transitions;
    if (events.empty() || _currentRow < 0)
    {
        return;
    }
    const auto duration = events.back().timeUsec;
    const auto width = _timelineThroughUsec - _timelineFromUsec;
    const auto newWidth = zoomIn ? std::max<qint64>(1, width / 2)
                                 : std::max<qint64>(1, width >= duration - width ? duration : width * 2);
    if (newWidth <= duration)
    {
        const auto center = events[_currentRow].timeUsec;
        const auto start = std::clamp(center - newWidth / 2, qint64(0), duration - newWidth);
        if (setTimelineWindow(start, start + newWidth))
        {
            seekWithinTimeline();
        }
    }
}

void SidepanelReplay::seek(int row, bool focusSubtree)
{
    if (row < 0 || row >= static_cast<int>(_log.transitions.size()))
    {
        return;
    }
    if (row < ui->timeSlider->minimum() || row > ui->timeSlider->maximum())
    {
        // A table or transition-number seek can pan the timeline without changing its span.
        const auto width = _timelineThroughUsec - _timelineFromUsec;
        const auto center = _log.transitions[row].timeUsec;
        const auto start = std::clamp(center - width / 2, qint64(0), _log.transitions.back().timeUsec - width);
        setTimelineWindow(start, start + width);
    }
    if (row != _currentRow)
    {
        updateGraph(row);
        _currentRow = row;
    }
    if (!_playClock.isValid())
    {
        _playStartUsec = _log.transitions[row].timeUsec;
    }
    const QSignalBlocker blockSlider(ui->timeSlider);
    const QSignalBlocker blockSpin(ui->spinBox);
    ui->timeSlider->setValue(row);
    ui->spinBox->setValue(row);
    highlightCurrentRow(true);
    if (focusSubtree)
    {
        const auto& node = _log.nodes[_log.transitions[row].node];
        emit requestSubtree(_log.subtrees[node.subtree].name);
    }
}

void SidepanelReplay::highlightCurrentRow(bool scroll)
{
    auto* selection = ui->tableView->selectionModel();
    const QSignalBlocker blockSelection(selection);
    const auto index = _filter->mapFromSource(_tableModel->index(_currentRow, 0));
    selection->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (index.isValid() && scroll)
    {
        ui->tableView->scrollTo(index, QAbstractItemView::EnsureVisible);
    }
}

void SidepanelReplay::updateGraph(int row)
{
    std::vector<std::vector<Replay::NodeState>> updates(_log.subtrees.size());
    auto addUpdate = [&](int nodeIndex) {
        const auto& node = _log.nodes[nodeIndex];
        const auto last = std::upper_bound(node.transitionRows.begin(), node.transitionRows.end(), row);
        auto& changes = updates[node.subtree];
        if (last == node.transitionRows.begin())
        {
            changes.push_back({node.index, NodeStatus::IDLE, node.initialStatus});
            return;
        }
        const auto& transition = _log.transitions[*std::prev(last)];
        changes.push_back({node.index, transition.previous, transition.status});
    };

    const auto first = std::min(row, _currentRow) + 1;
    const auto last = std::max(row, _currentRow);
    if (_currentRow < 0 || last - first >= static_cast<int>(_log.nodes.size()))
    {
        for (int i = 0; i < static_cast<int>(_log.nodes.size()); ++i)
        {
            addUpdate(i);
        }
    }
    else
    {
        std::vector<int> changed;
        changed.reserve(last - first + 1);
        for (int i = first; i <= last; ++i)
        {
            changed.push_back(_log.transitions[i].node);
        }
        std::sort(changed.begin(), changed.end());
        changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
        for (const int node : changed)
        {
            addUpdate(node);
        }
    }
    for (size_t subtree = 0; subtree < updates.size(); ++subtree)
    {
        if (!updates[subtree].empty())
        {
            emit changeNodeStyle(_log.subtrees[subtree].name, updates[subtree]);
        }
    }
}

void SidepanelReplay::updateFilter()
{
    const QSignalBlocker blockSelection(ui->tableView->selectionModel());
    _filter->setFilter(ui->lineEditFilter->text().trimmed(), ui->lineEditExclude->text().trimmed(),
                       usec(ui->timeFrom->value()),
                       usec(ui->timeThrough->value()));
    ui->exportButton->setEnabled(!_log.nodes.empty());
    highlightCurrentRow(false);
}

void SidepanelReplay::on_pushButtonPlay_toggled(bool checked)
{
    const bool hasEvents = !_log.transitions.empty();
    ui->timeSlider->setEnabled(!checked && hasEvents);
    ui->spinBox->setEnabled(!checked && hasEvents);
    ui->tableView->setEnabled(!checked);
    ui->pushButtonPlay->setToolTip(checked ? tr("Pause playback") : tr("Play the recorded log"));
    if (!checked || !hasEvents)
    {
        _playTimer->stop();
        if (_playClock.isValid())
        {
            _playStartUsec = playbackPosition();
            _playClock.invalidate();
        }
        return;
    }
    if (_currentRow < 0 || _currentRow == ui->timeSlider->maximum())
    {
        seek(ui->timeSlider->minimum());
    }
    _playClock.start();
    _playTimer->start();
}

void SidepanelReplay::onSpeedChanged()
{
    if (_playClock.isValid())
    {
        _playStartUsec = playbackPosition();
        _playClock.start();
    }
    _playRate = ui->playSpeed->currentData().toDouble();
}

double SidepanelReplay::playbackPosition() const
{
    return _playStartUsec + _playClock.nsecsElapsed() / 1000.0 * _playRate;
}

void SidepanelReplay::onPlayUpdate()
{
    if (!ui->pushButtonPlay->isChecked() || _currentRow < 0)
    {
        return;
    }
    const auto& events = _log.transitions;
    const auto timelineEnd = events.begin() + ui->timeSlider->maximum() + 1;
    const auto goal = std::min(static_cast<double>(std::prev(timelineEnd)->timeUsec), playbackPosition());
    const auto next = std::upper_bound(events.begin() + _currentRow, timelineEnd, goal,
        [](double time, const Replay::Transition& transition) { return time < transition.timeUsec; });
    const int row = static_cast<int>(next - events.begin()) - 1;
    if (row != _currentRow)
    {
        seek(row);
    }
    if (next == timelineEnd)
    {
        ui->pushButtonPlay->setChecked(false);
    }
}

void SidepanelReplay::showProfile()
{
    ui->pushButtonPlay->setChecked(false);
    const auto from = usec(ui->timeFrom->value());
    const auto through = usec(ui->timeThrough->value());
    const auto stats = Replay::profile(_log, from, through);

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Node execution profile"));
    dialog.resize(850, 430);
    auto* layout = new QVBoxLayout(&dialog);
    auto* summary = new QLabel(tr("Running time and status entries from %1 to %2 seconds")
        .arg(QLocale().toString(ui->timeFrom->value()), QLocale().toString(ui->timeThrough->value())));
    layout->addWidget(summary);

    auto* table = new QTableView(&dialog);
    auto* model = new QStandardItemModel(table);
    const QStringList headers{tr("Node"), tr("Tree instance"), tr("UID"), tr("Running (ms)"),
                              tr("Entries"), tr("Idle"), tr("Running"), tr("Success"),
                              tr("Failure"), tr("Skipped")};
    model->setHorizontalHeaderLabels(headers);
    auto number = [](QVariant value) {
        auto* item = new QStandardItem();
        item->setData(value, Qt::DisplayRole);
        return item;
    };
    for (size_t i = 0; i < _log.nodes.size(); ++i)
    {
        const auto& node = _log.nodes[i];
        if (!_filter->matchesNode(node))
        {
            continue;
        }
        const auto& result = stats[i];
        QList<QStandardItem*> items{new QStandardItem(node.instanceName),
            new QStandardItem(_log.subtrees[node.subtree].name),
            number(node.uid), number(result.runningUsec / 1000.0),
            number(std::accumulate(result.statusCounts.begin(), result.statusCounts.end(), 0))};
        for (const auto count : result.statusCounts)
        {
            items.push_back(number(count));
        }
        model->appendRow(items);
    }
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->setModel(model);
    table->setSortingEnabled(true);
    table->sortByColumn(3, Qt::DescendingOrder);
    table->setColumnWidth(2, 60);
    for (int column = 4; column < headers.size(); ++column)
    {
        table->setColumnWidth(column, 66);
    }
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    layout->addWidget(table);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void SidepanelReplay::exportFilteredTransitions()
{
    ui->pushButtonPlay->setChecked(false);
    QSettings settings;
    const auto directory = settings.value("SidepanelReplay.lastExportDirectory", QDir::homePath()).toString();
    QFileDialog dialog(this, tr("Export filtered transitions"), directory, tr("JSON files (*.json)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setDefaultSuffix(QStringLiteral("json"));
    dialog.selectFile(QStringLiteral("transitions.json"));
    connect(_tableModel, &QAbstractItemModel::modelAboutToBeReset, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    const auto path = dialog.selectedFiles().first();
    std::vector<int> rows;
    rows.reserve(_filter->rowCount());
    for (int i = 0; i < _filter->rowCount(); ++i)
    {
        rows.push_back(_filter->mapToSource(_filter->index(i, 0)).row());
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !Replay::writeQueryJson(file, _log, rows) || !file.commit())
    {
        QMessageBox::warning(this, tr("Could not export filtered transitions"), file.errorString());
        return;
    }
    settings.setValue("SidepanelReplay.lastExportDirectory", QFileInfo(path).absolutePath());
}
