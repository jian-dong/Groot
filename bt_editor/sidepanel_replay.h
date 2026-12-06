#ifndef SIDEPANEL_REPLAY_H
#define SIDEPANEL_REPLAY_H

#include <QElapsedTimer>
#include <QFrame>
#include <optional>

#include "replay_log.h"

class QTimer;
class ReplayTransitionFilter;
class ReplayTransitionModel;

namespace Ui {
class SidepanelReplay;
}

class SidepanelReplay : public QFrame
{
    Q_OBJECT

public:
    explicit SidepanelReplay(QWidget* parent = nullptr);
    ~SidepanelReplay() override;

    void clear();
    bool loadLog(const QByteArray& content, QString* error = nullptr);
    bool openLogFile(const QString& path, QString* error = nullptr);
    size_t transitionsCount() const { return _log.transitions.size(); }

public slots:
    void on_LoadLog();

private slots:
    void on_pushButtonPlay_toggled(bool checked);
    void on_spinBox_valueChanged(int value);
    void on_timeSlider_valueChanged(int value);
    void onPlayUpdate();

signals:
    void logAboutToLoad();
    void loadBehaviorTree(const AbsBehaviorTree& tree, const QString& name);
    // Both statuses come from the log so rendering is independent of seek direction.
    void changeNodeStyle(const QString& bt_name,
                         const std::vector<Replay::NodeState>& node_status);
    void addNewModel(const NodeModel& new_model);
    void requestSubtree(const QString& tree);

private:
    void loadLogFileAsync(const QString& path, std::optional<qint64> session);
    void displayLog(Replay::Log log);
    void resetTimeline();
    void updateFilter();
    void chooseTimelineRange();
    void zoomTimeline(bool zoomIn);
    bool setTimelineWindow(qint64 fromUsec, qint64 throughUsec);
    void seekWithinTimeline();
    void seek(int row, bool focusSubtree = false);
    void highlightCurrentRow(bool scroll);
    void updateGraph(int row);
    void onSpeedChanged();
    double playbackPosition() const;
    void showProfile();
    void exportFilteredTransitions();

    Ui::SidepanelReplay* ui;
    Replay::Log _log;
    ReplayTransitionModel* _tableModel;
    ReplayTransitionFilter* _filter;
    QTimer* _playTimer;
    QElapsedTimer _playClock;
    double _playStartUsec = 0.0;
    double _playRate = 1.0;
    int _currentRow = -1;
    qint64 _timelineFromUsec = 0;
    qint64 _timelineThroughUsec = 0;
    quint64 _fileLoadRevision = 0;
    bool _fileLoadInProgress = false;
};

#endif // SIDEPANEL_REPLAY_H
