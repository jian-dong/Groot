#include "sidepanel_replay.h"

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

#include "mainwindow.h"
#include "ui_sidepanel_replay.h"

namespace {

QString statusName(NodeStatus status) {
  return QString::fromStdString(BT::toStr(status));
}

QColor statusColor(NodeStatus status) {
  switch (status) {
    case NodeStatus::SUCCESS:
      return QColor(170, 223, 175);
    case NodeStatus::FAILURE:
      return QColor(245, 180, 179);
    case NodeStatus::RUNNING:
      return QColor(245, 202, 132);
    case NodeStatus::SKIPPED:
      return QColor(188, 203, 238);
    case NodeStatus::IDLE:
      return QColor(223, 225, 228);
  }
  return {};
}

qint64 usec(double seconds) {
  const double microseconds = seconds * 1000000.0;
  return microseconds >= static_cast<double>(std::numeric_limits<qint64>::max())
             ? std::numeric_limits<qint64>::max()
             : std::llround(microseconds);
}

struct ReplayFileResult {
  std::optional<Replay::Log> log;
  std::vector<Replay::DatabaseSession> sessions;
  QString error;
};

ReplayFileResult readLogFile(const QString& path,
                             std::optional<qint64> session = std::nullopt) {
  ReplayFileResult result;
  try {
    if (session) {
      result.log = Replay::readDatabase(path, *session);
      return result;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      result.error = file.errorString();
      return result;
    }
    if (file.peek(16) == QByteArray("SQLite format 3\0", 16)) {
      file.close();
      result.sessions = Replay::databaseSessions(path);
      if (result.sessions.size() == 1) {
        result.log = Replay::readDatabase(path, result.sessions.front().id);
        result.sessions.clear();
      }
    } else {
      const auto content = file.readAll();
      if (file.error() != QFileDevice::NoError) {
        result.error = file.errorString();
      } else if (content.size() != file.size()) {
        result.error = QCoreApplication::translate(
            "SidepanelReplay", "The file changed while it was being read.");
      } else {
        result.log = Replay::read(content);
      }
    }
  } catch (const std::exception& exception) {
    result.error = QString::fromUtf8(exception.what());
  }
  return result;
}

std::optional<qint64> chooseLogSession(
    QWidget* parent, const std::vector<Replay::DatabaseSession>& sessions) {
  QStringList labels;
  for (const auto& entry : sessions) {
    labels << QCoreApplication::translate("SidepanelReplay", "Session %1 · %2")
                  .arg(entry.id)
                  .arg(entry.date);
  }
  bool accepted = false;
  const auto selected = QInputDialog::getItem(
      parent,
      QCoreApplication::translate("SidepanelReplay", "Execution log sessions"),
      QCoreApplication::translate("SidepanelReplay", "Recording"), labels, 0,
      false, &accepted);
  const auto index = labels.indexOf(selected);
  if (!accepted || index < 0) {
    return std::nullopt;
  }
  return sessions.at(index).id;
}

}  // namespace

class ReplayTransitionModel : public QAbstractTableModel {
 public:
  ReplayTransitionModel(Replay::Log& log, QObject* parent)
      : QAbstractTableModel(parent), _log(log) {}

  void replace(Replay::Log log) {
    beginResetModel();
    _log = std::move(log);
    endResetModel();
  }

  int rowCount(const QModelIndex& parent = {}) const override {
    return parent.isValid() ? 0 : static_cast<int>(_log.transitions.size());
  }

  int columnCount(const QModelIndex& parent = {}) const override {
    return parent.isValid() ? 0 : 4;
  }

  QVariant headerData(int section, Qt::Orientation orientation,
                      int role) const override {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
      return {};
    }
    switch (section) {
      case 0:
        return SidepanelReplay::tr("Time (s)");
      case 1:
        return SidepanelReplay::tr("Node");
      case 2:
        return SidepanelReplay::tr("Previous");
      case 3:
        return SidepanelReplay::tr("Status");
    }
    return {};
  }

  QVariant data(const QModelIndex& index, int role) const override {
    if (!index.isValid() || index.row() >= rowCount()) {
      return {};
    }

    const auto& transition = _log.transitions[index.row()];
    const auto& node = _log.nodes[transition.node];
    switch (index.column()) {
      case 0:
        if (role == Qt::DisplayRole) {
          return QString::number(transition.timeUsec / 1000000.0, 'f', 6);
        }
        if (role == Qt::ToolTipRole &&
            _log.epochUsec <=
                std::numeric_limits<qint64>::max() - transition.timeUsec) {
          return SidepanelReplay::tr("Source timestamp (µs): %1")
              .arg(_log.epochUsec + transition.timeUsec);
        }
        break;
      case 1:
        if (role == Qt::DisplayRole) {
          return node.instanceName;
        }
        if (role == Qt::ToolTipRole) {
          auto text = SidepanelReplay::tr("%1 / %2 (%3, UID %4)")
                          .arg(_log.subtrees[node.subtree].name,
                               node.instanceName, node.registrationId)
                          .arg(node.uid);
          const auto annotation = _log.annotations.find(index.row());
          if (annotation != _log.annotations.end()) {
            text += QStringLiteral("\n") + annotation->second;
          }
          return QStringLiteral("<qt>%1</qt>")
              .arg(text.toHtmlEscaped().replace("\n", "<br>"));
        }
        break;
      case 2:
      case 3: {
        const auto status =
            index.column() == 2 ? transition.previous : transition.status;
        if (role == Qt::DisplayRole) {
          return statusName(status);
        }
        if (role == Qt::BackgroundRole) {
          return statusColor(status);
        }
        if (role == Qt::ForegroundRole) {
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

class ReplayTransitionFilter : public QSortFilterProxyModel {
 public:
  ReplayTransitionFilter(const Replay::Log& log, QObject* parent)
      : QSortFilterProxyModel(parent), _log(log) {}

  void setFilter(QString include, QString exclude, qint64 from,
                 qint64 through) {
    _from = from;
    _through = through;
    if (include != _include || exclude != _exclude ||
        (hasNodeFilter() &&
         _matchingNodes.size() != static_cast<int>(_log.nodes.size()))) {
      _include = std::move(include);
      _exclude = std::move(exclude);
      _matchingNodes.clear();
      if (hasNodeFilter()) {
        _matchingNodes.resize(static_cast<int>(_log.nodes.size()));
        for (int i = 0; i < _matchingNodes.size(); ++i) {
          _matchingNodes.setBit(i, matchesNode(_log.nodes[i]));
        }
      }
    }
    invalidateFilter();
  }

  void clearNodeMatches() { _matchingNodes.clear(); }

  bool matchesNode(const Replay::Node& node) const {
    auto contains = [&node](const QString& text) {
      return node.instanceName.contains(text, Qt::CaseInsensitive) ||
             node.registrationId.contains(text, Qt::CaseInsensitive);
    };
    return (_include.isEmpty() || contains(_include)) &&
           (_exclude.isEmpty() || !contains(_exclude));
  }

 protected:
  bool filterAcceptsRow(int row, const QModelIndex&) const override {
    const auto& transition = _log.transitions[row];
    if (transition.timeUsec < _from || transition.timeUsec > _through) {
      return false;
    }
    return !hasNodeFilter() ||
           (_matchingNodes.isEmpty() ? matchesNode(_log.nodes[transition.node])
                                     : _matchingNodes.testBit(transition.node));
  }

 private:
  bool hasNodeFilter() const {
    return !_include.isEmpty() || !_exclude.isEmpty();
  }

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
      _playTimer(new QTimer(this)) {
  ui->setupUi(this);

  _filter->setSourceModel(_tableModel);
  connect(_tableModel, &QAbstractItemModel::modelAboutToBeReset, _filter,
          &ReplayTransitionFilter::clearNodeMatches);
  ui->tableView->setModel(_filter);
  ui->tableView->horizontalHeader()->setSectionResizeMode(1,
                                                          QHeaderView::Stretch);
  ui->tableView->setColumnWidth(0, 94);
  ui->tableView->setColumnWidth(2, 74);
  ui->tableView->setColumnWidth(3, 74);
  connect(ui->tableView->selectionModel(),
          &QItemSelectionModel::currentRowChanged, this,
          [this](const QModelIndex& index) {
            if (index.isValid() && !ui->pushButtonPlay->isChecked()) {
              seek(_filter->mapToSource(index).row(), true);
            }
          });
  connect(ui->tableView, &QTableView::clicked, this,
          [this](const QModelIndex& index) {
            if (!ui->pushButtonPlay->isChecked()) {
              seek(_filter->mapToSource(index).row(), true);
            }
          });
  connect(ui->lineEditFilter, &QLineEdit::textChanged, this,
          &SidepanelReplay::updateFilter);
  connect(ui->lineEditExclude, &QLineEdit::textChanged, this,
          &SidepanelReplay::updateFilter);
  connect(ui->timeFrom, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
          &SidepanelReplay::updateFilter);
  connect(ui->timeThrough, qOverload<double>(&QDoubleSpinBox::valueChanged),
          this, &SidepanelReplay::updateFilter);
  for (double rate : {0.25, 0.5, 1.0, 2.0, 4.0, 8.0}) {
    ui->playSpeed->addItem(tr("%1×").arg(QLocale().toString(rate)), rate);
  }
  ui->playSpeed->setCurrentIndex(2);
  connect(ui->playSpeed, qOverload<int>(&QComboBox::currentIndexChanged), this,
          &SidepanelReplay::onSpeedChanged);
  connect(ui->profileButton, &QPushButton::clicked, this,
          &SidepanelReplay::showProfile);
  connect(ui->exportButton, &QPushButton::clicked, this,
          &SidepanelReplay::exportFilteredTransitions);
  connect(ui->timelineRangeButton, &QPushButton::clicked, this,
          &SidepanelReplay::chooseTimelineRange);
  connect(ui->timelineZoomIn, &QToolButton::clicked, this,
          [this] { zoomTimeline(true); });
  connect(ui->timelineZoomOut, &QToolButton::clicked, this,
          [this] { zoomTimeline(false); });
  connect(ui->timelineResetButton, &QPushButton::clicked, this, [this] {
    if (auto changes = _timeline.setWindow(0, _timeline.durationUsec())) {
      syncTimeline(*changes);
    }
  });

  _clock.start();
  _playTimer->setInterval(16);
  _playTimer->setTimerType(Qt::PreciseTimer);
  connect(_playTimer, &QTimer::timeout, this, &SidepanelReplay::onPlayUpdate);
  resetTimeline();
}

SidepanelReplay::~SidepanelReplay() {
  _playTimer->stop();
  ui->tableView->setModel(nullptr);
  delete _filter;
  delete _tableModel;
  delete ui;
}

void SidepanelReplay::clear() {
  ++_fileLoadRevision;
  _tableModel->replace({});
  resetTimeline();
}

void SidepanelReplay::resetTimeline() {
  const auto changes = _timeline.reset();
  const bool loaded = !_log.nodes.empty();
  const bool hasEvents = _timeline.row() >= 0;
  const auto duration = _timeline.durationUsec() / 1000000.0;
  const auto maximum =
      std::max(0, static_cast<int>(_log.transitions.size()) - 1);

  const QSignalBlocker blockSpin(ui->spinBox);
  const QSignalBlocker blockFrom(ui->timeFrom);
  const QSignalBlocker blockThrough(ui->timeThrough);
  ui->spinBox->setRange(0, maximum);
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
  syncTimeline(changes);
}

void SidepanelReplay::on_LoadLog() {
  if (_fileLoadInProgress) {
    return;
  }
  const QSettings settings;
  const auto directory =
      settings.value("SidepanelReplay.lastLoadDirectory", QDir::homePath())
          .toString();
  const auto path =
      QFileDialog::getOpenFileName(this, tr("Open execution log"), directory,
                                   tr("Execution logs (*.btlog *.btdb "
                                      "*.db3);;Binary logs (*.btlog);;"
                                      "SQLite logs (*.btdb *.db3)"));
  if (!path.isEmpty()) {
    loadLogFileAsync(path, std::nullopt);
  }
}

void SidepanelReplay::loadLogFileAsync(const QString& path,
                                       std::optional<qint64> session) {
  const auto revision = ++_fileLoadRevision;
  _fileLoadInProgress = true;
  setCursor(Qt::BusyCursor);
  using Result = std::shared_ptr<ReplayFileResult>;
  auto* watcher = new QFutureWatcher<Result>(this);
  connect(watcher, &QFutureWatcher<Result>::finished, this,
          [this, watcher, path, revision] {
            auto result = watcher->result();
            watcher->deleteLater();
            _fileLoadInProgress = false;
            unsetCursor();
            if (revision != _fileLoadRevision) {
              return;
            }
            if (!result->error.isEmpty()) {
              QMessageBox::warning(this, tr("Could not load execution log"),
                                   result->error);
            } else if (result->log) {
              displayLog(std::move(*result->log));
              QSettings().setValue("SidepanelReplay.lastLoadDirectory",
                                   QFileInfo(path).absolutePath());
            } else if (!result->sessions.empty()) {
              const auto picked = chooseLogSession(this, result->sessions);
              if (picked && revision == _fileLoadRevision) {
                loadLogFileAsync(path, picked);
              }
            }
          });
  watcher->setFuture(QtConcurrent::run([path, session] {
    return std::make_shared<ReplayFileResult>(readLogFile(path, session));
  }));
}

bool SidepanelReplay::openLogFile(const QString& path, QString* error) {
  if (error) {
    error->clear();
  }
  if (path.isEmpty()) {
    return false;
  }
  ++_fileLoadRevision;
  auto result = readLogFile(path);
  if (!result.sessions.empty()) {
    const auto session = chooseLogSession(this, result.sessions);
    if (!session) {
      return false;
    }
    result = readLogFile(path, session);
  }
  if (!result.log) {
    if (error) {
      *error = std::move(result.error);
    }
    return false;
  }
  displayLog(std::move(*result.log));
  QSettings().setValue("SidepanelReplay.lastLoadDirectory",
                       QFileInfo(path).absolutePath());
  return true;
}

bool SidepanelReplay::loadLog(const QByteArray& content, QString* error) {
  ++_fileLoadRevision;
  if (error) {
    error->clear();
  }
  Replay::Log parsed;
  try {
    parsed = Replay::read(content);
  } catch (const std::exception& exception) {
    if (error) {
      *error = QString::fromUtf8(exception.what());
    }
    return false;
  }
  displayLog(std::move(parsed));
  return true;
}

void SidepanelReplay::displayLog(Replay::Log parsed) {
  _playTimer->stop();
  emit logAboutToLoad();
  std::set<QString> registered;
  for (const auto& subtree : parsed.subtrees) {
    for (const auto& node : subtree.tree.nodes()) {
      const auto& id = node.model.registration_ID;
      if (BuiltinNodeModels().count(id) == 0 && registered.insert(id).second) {
        emit addNewModel(node.model);
      }
    }
  }
  for (const auto& subtree : parsed.subtrees) {
    emit loadBehaviorTree(subtree.tree, subtree.name);
  }
  if (auto* mainWindow = qobject_cast<MainWindow*>(window())) {
    mainWindow->lockEditing(true);
  }

  _tableModel->replace(std::move(parsed));
  resetTimeline();
}

void SidepanelReplay::on_spinBox_valueChanged(int value) { seek(value); }

void SidepanelReplay::on_timeSlider_valueChanged(int value) { seek(value); }

void SidepanelReplay::chooseTimelineRange() {
  if (_timeline.row() < 0) {
    return;
  }
  ui->pushButtonPlay->setChecked(false);
  QDialog dialog(this);
  dialog.setWindowTitle(tr("Timeline range"));
  auto* layout = new QFormLayout(&dialog);
  auto addBound = [&](const QString& label, const QString& name,
                      qint64 position) {
    auto* field = new QDoubleSpinBox(&dialog);
    field->setObjectName(name);
    field->setDecimals(6);
    field->setSuffix(tr(" s"));
    field->setMaximum(_timeline.durationUsec() / 1000000.0);
    field->setValue(position / 1000000.0);
    layout->addRow(label, field);
    return field;
  };
  auto* from = addBound(tr("From"), QStringLiteral("timelineFrom"),
                        _timeline.window().fromUsec);
  auto* through = addBound(tr("Through"), QStringLiteral("timelineThrough"),
                           _timeline.window().throughUsec);
  auto* status = new QLabel(tr("Playback and seeking use this range. The "
                               "transition filter stays unchanged."),
                            &dialog);
  status->setWordWrap(true);
  layout->addRow(status);
  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  layout->addRow(buttons);
  std::optional<Replay::Timeline::Updates> changes;
  connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    changes = _timeline.setWindow(usec(from->value()), usec(through->value()));
    if (changes) {
      dialog.accept();
    } else {
      status->setText(
          tr("Choose an ordered range containing at least one transition."));
    }
  });
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  connect(_tableModel, &QAbstractItemModel::modelAboutToBeReset, &dialog,
          &QDialog::reject);
  if (dialog.exec() == QDialog::Accepted && changes) {
    syncTimeline(*changes);
  }
}

void SidepanelReplay::zoomTimeline(bool zoomIn) {
  syncTimeline(_timeline.zoom(zoomIn));
}

void SidepanelReplay::seek(int row, bool focusSubtree) {
  if (row < 0 || row >= static_cast<int>(_log.transitions.size())) {
    return;
  }
  syncTimeline(_timeline.seek(row));
  if (focusSubtree) {
    const auto& node = _log.nodes[_log.transitions[row].node];
    emit requestSubtree(_log.subtrees[node.subtree].name);
  }
}

void SidepanelReplay::syncTimeline(const Replay::Timeline::Updates& changes) {
  const bool hasEvents = _timeline.row() >= 0;
  const bool playing = _timeline.playing();
  const auto& window = _timeline.window();
  const auto duration = _timeline.durationUsec();
  const auto width = window.throughUsec - window.fromUsec;
  const QSignalBlocker blockPlay(ui->pushButtonPlay);
  const QSignalBlocker blockSlider(ui->timeSlider);
  const QSignalBlocker blockSpin(ui->spinBox);
  ui->pushButtonPlay->setChecked(playing);
  ui->pushButtonPlay->setEnabled(hasEvents);
  ui->pushButtonPlay->setToolTip(playing ? tr("Pause playback")
                                         : tr("Play the recorded log"));
  ui->timeSlider->setRange(window.firstRow, window.lastRow);
  ui->timeSlider->setValue(_timeline.row());
  ui->timeSlider->setEnabled(!playing && hasEvents);
  ui->spinBox->setValue(_timeline.row());
  ui->spinBox->setEnabled(!playing && hasEvents);
  ui->tableView->setEnabled(!playing);
  ui->playSpeed->setEnabled(hasEvents);
  ui->timelineRangeButton->setEnabled(duration > 0);
  ui->timelineZoomIn->setEnabled(width > 1);
  ui->timelineZoomOut->setEnabled(width < duration);
  ui->timelineResetButton->setEnabled(width < duration);
  auto label = [this, hasEvents](qint64 time) {
    return hasEvents
               ? tr("%1 s").arg(QLocale().toString(time / 1000000.0, 'f', 6))
               : QString{};
  };
  ui->timelineStartLabel->setText(label(window.fromUsec));
  ui->timelineEndLabel->setText(label(window.throughUsec));
  if (!playing) {
    _playTimer->stop();
  } else if (!_playTimer->isActive()) {
    _playTimer->start();
  }
  for (size_t subtree = 0; subtree < changes.size(); ++subtree) {
    if (!changes[subtree].empty()) {
      emit changeNodeStyle(_log.subtrees[subtree].name, changes[subtree]);
    }
  }
  highlightCurrentRow(true);
}

void SidepanelReplay::highlightCurrentRow(bool scroll) {
  auto* selection = ui->tableView->selectionModel();
  const QSignalBlocker blockSelection(selection);
  const auto index =
      _filter->mapFromSource(_tableModel->index(_timeline.row(), 0));
  selection->setCurrentIndex(
      index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  if (index.isValid() && scroll) {
    ui->tableView->scrollTo(index, QAbstractItemView::EnsureVisible);
  }
}

void SidepanelReplay::updateFilter() {
  const QSignalBlocker blockSelection(ui->tableView->selectionModel());
  _filter->setFilter(ui->lineEditFilter->text().trimmed(),
                     ui->lineEditExclude->text().trimmed(),
                     usec(ui->timeFrom->value()),
                     usec(ui->timeThrough->value()));
  ui->exportButton->setEnabled(!_log.nodes.empty());
  highlightCurrentRow(false);
}

void SidepanelReplay::on_pushButtonPlay_toggled(bool checked) {
  syncTimeline(_timeline.setPlaying(checked, _clock.nsecsElapsed()));
}

void SidepanelReplay::onSpeedChanged() {
  _timeline.setRate(ui->playSpeed->currentData().toDouble(),
                    _clock.nsecsElapsed());
}

void SidepanelReplay::onPlayUpdate() {
  const auto previous = _timeline.row();
  const auto changes = _timeline.advance(_clock.nsecsElapsed());
  if (previous != _timeline.row() || !_timeline.playing()) {
    syncTimeline(changes);
  }
}

void SidepanelReplay::showProfile() {
  ui->pushButtonPlay->setChecked(false);
  const auto from = usec(ui->timeFrom->value());
  const auto through = usec(ui->timeThrough->value());
  const auto stats = Replay::profile(_log, from, through);

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Node execution profile"));
  dialog.resize(850, 430);
  auto* layout = new QVBoxLayout(&dialog);
  auto* summary =
      new QLabel(tr("Running time and status entries from %1 to %2 seconds")
                     .arg(QLocale().toString(ui->timeFrom->value()),
                          QLocale().toString(ui->timeThrough->value())));
  layout->addWidget(summary);

  auto* table = new QTableView(&dialog);
  auto* model = new QStandardItemModel(table);
  const QStringList headers{
      tr("Node"),    tr("Tree instance"), tr("UID"),     tr("Running (ms)"),
      tr("Entries"), tr("Idle"),          tr("Running"), tr("Success"),
      tr("Failure"), tr("Skipped")};
  model->setHorizontalHeaderLabels(headers);
  auto number = [](QVariant value) {
    auto* item = new QStandardItem();
    item->setData(value, Qt::DisplayRole);
    return item;
  };
  for (size_t i = 0; i < _log.nodes.size(); ++i) {
    const auto& node = _log.nodes[i];
    if (!_filter->matchesNode(node)) {
      continue;
    }
    const auto& result = stats[i];
    QList<QStandardItem*> items{
        new QStandardItem(node.instanceName),
        new QStandardItem(_log.subtrees[node.subtree].name), number(node.uid),
        number(result.runningUsec / 1000.0),
        number(std::accumulate(result.statusCounts.begin(),
                               result.statusCounts.end(), 0))};
    for (const auto count : result.statusCounts) {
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
  for (int column = 4; column < headers.size(); ++column) {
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

void SidepanelReplay::exportFilteredTransitions() {
  ui->pushButtonPlay->setChecked(false);
  QSettings settings;
  const auto directory =
      settings.value("SidepanelReplay.lastExportDirectory", QDir::homePath())
          .toString();
  QFileDialog dialog(this, tr("Export filtered transitions"), directory,
                     tr("JSON files (*.json)"));
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setFileMode(QFileDialog::AnyFile);
  dialog.setDefaultSuffix(QStringLiteral("json"));
  dialog.selectFile(QStringLiteral("transitions.json"));
  connect(_tableModel, &QAbstractItemModel::modelAboutToBeReset, &dialog,
          &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  const auto path = dialog.selectedFiles().first();
  std::vector<int> rows;
  rows.reserve(_filter->rowCount());
  for (int i = 0; i < _filter->rowCount(); ++i) {
    rows.push_back(_filter->mapToSource(_filter->index(i, 0)).row());
  }

  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) ||
      !Replay::writeQueryJson(file, _log, rows) || !file.commit()) {
    QMessageBox::warning(this, tr("Could not export filtered transitions"),
                         file.errorString());
    return;
  }
  settings.setValue("SidepanelReplay.lastExportDirectory",
                    QFileInfo(path).absolutePath());
}
