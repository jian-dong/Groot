#ifndef REPLAY_TIMELINE_H
#define REPLAY_TIMELINE_H

#include <optional>
#include <vector>

#include "replay_log.h"

namespace Replay {

class Timeline {
 public:
  struct Window {
    qint64 fromUsec = 0;
    qint64 throughUsec = 0;
    int firstRow = 0;
    int lastRow = 0;
  };
  using Updates = std::vector<std::vector<NodeState>>;

  explicit Timeline(const Log& log) : _log(log) {}

  // Reset after replacing the log. Clock inputs are monotonic nanoseconds.
  Updates reset();
  Updates seek(int row);
  std::optional<Updates> setWindow(qint64 fromUsec, qint64 throughUsec);
  Updates zoom(bool zoomIn);
  Updates setPlaying(bool playing, qint64 nowNs);
  void setRate(double rate, qint64 nowNs);
  Updates advance(qint64 nowNs);

  const Window& window() const { return _window; }
  qint64 durationUsec() const;
  int row() const { return _row; }
  bool playing() const { return _playing; }

 private:
  bool selectWindow(qint64 fromUsec, qint64 throughUsec);
  Updates moveToRow(int row);
  double playbackPosition(qint64 nowNs) const;

  const Log& _log;
  Window _window;
  double _startUsec = 0;
  double _rate = 1;
  qint64 _startNs = 0;
  int _row = -1;
  bool _playing = false;
};

}  // namespace Replay

#endif  // REPLAY_TIMELINE_H
