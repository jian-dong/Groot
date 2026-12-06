#include "replay_timeline.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace Replay {

qint64 Timeline::durationUsec() const {
  return _log.transitions.empty() ? 0 : _log.transitions.back().timeUsec;
}

Timeline::Updates Timeline::reset() {
  _window = {};
  _row = -1;
  _playing = false;
  _startUsec = 0;
  if (!selectWindow(0, durationUsec())) {
    return {};
  }
  return moveToRow(_window.firstRow);
}

bool Timeline::selectWindow(qint64 fromUsec, qint64 throughUsec) {
  const auto& events = _log.transitions;
  if (events.empty() || fromUsec < 0 || fromUsec > throughUsec ||
      throughUsec > durationUsec()) {
    return false;
  }
  const auto first = std::lower_bound(events.begin(), events.end(), fromUsec,
                                      [](const Transition& event, qint64 time) {
                                        return event.timeUsec < time;
                                      });
  const auto end = std::upper_bound(first, events.end(), throughUsec,
                                    [](qint64 time, const Transition& event) {
                                      return time < event.timeUsec;
                                    });
  if (first == end) {
    return false;
  }
  _window = {fromUsec, throughUsec, static_cast<int>(first - events.begin()),
             static_cast<int>(end - events.begin()) - 1};
  return true;
}

std::optional<Timeline::Updates> Timeline::setWindow(qint64 fromUsec,
                                                     qint64 throughUsec) {
  if (!selectWindow(fromUsec, throughUsec)) {
    return std::nullopt;
  }
  _playing = false;
  return moveToRow(std::clamp(_row, _window.firstRow, _window.lastRow));
}

Timeline::Updates Timeline::zoom(bool zoomIn) {
  if (_row < 0) {
    return {};
  }
  const auto duration = durationUsec();
  const auto width = _window.throughUsec - _window.fromUsec;
  const auto newWidth =
      zoomIn ? std::max<qint64>(1, width / 2)
             : (width >= duration - width ? duration : width * 2);
  if (newWidth > duration) {
    return {};
  }
  const auto center = _log.transitions[_row].timeUsec;
  const auto start =
      std::clamp(center - newWidth / 2, qint64(0), duration - newWidth);
  return setWindow(start, start + newWidth).value_or(Updates{});
}

Timeline::Updates Timeline::seek(int row) {
  if (row < 0 || row >= static_cast<int>(_log.transitions.size())) {
    return {};
  }
  if (row < _window.firstRow || row > _window.lastRow) {
    const auto width = _window.throughUsec - _window.fromUsec;
    const auto center = _log.transitions[row].timeUsec;
    const auto start =
        std::clamp(center - width / 2, qint64(0), durationUsec() - width);
    selectWindow(start, start + width);
  }
  return moveToRow(row);
}

Timeline::Updates Timeline::moveToRow(int row) {
  if (!_playing) {
    _startUsec = _log.transitions[row].timeUsec;
  }
  if (_row == row) {
    return {};
  }
  std::vector<std::vector<NodeState>> updates(_log.subtrees.size());
  auto addUpdate = [&](int nodeIndex) {
    const auto& node = _log.nodes[nodeIndex];
    const auto last = std::upper_bound(node.transitionRows.begin(),
                                       node.transitionRows.end(), row);
    auto& changes = updates[node.subtree];
    if (last == node.transitionRows.begin()) {
      changes.push_back({node.index, NodeStatus::IDLE, node.initialStatus});
      return;
    }
    const auto& event = _log.transitions[*std::prev(last)];
    changes.push_back({node.index, event.previous, event.status});
  };

  const auto first = std::min(row, _row) + 1;
  const auto last = std::max(row, _row);
  if (_row < 0 || last - first >= static_cast<int>(_log.nodes.size())) {
    for (int i = 0; i < static_cast<int>(_log.nodes.size()); ++i) {
      addUpdate(i);
    }
  } else {
    std::vector<int> changed;
    changed.reserve(last - first + 1);
    for (int i = first; i <= last; ++i) {
      changed.push_back(_log.transitions[i].node);
    }
    std::sort(changed.begin(), changed.end());
    changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
    for (const int node : changed) {
      addUpdate(node);
    }
  }
  _row = row;
  return updates;
}

Timeline::Updates Timeline::setPlaying(bool playing, qint64 nowNs) {
  if (playing == _playing || _log.transitions.empty()) {
    return {};
  }
  if (!playing) {
    _startUsec = playbackPosition(nowNs);
    _playing = false;
    return {};
  }
  Updates changes;
  if (_row < 0 || _row == _window.lastRow) {
    changes = moveToRow(_window.firstRow);
  }
  _startNs = nowNs;
  _playing = true;
  return changes;
}

void Timeline::setRate(double rate, qint64 nowNs) {
  if (!std::isfinite(rate) || rate <= 0) {
    return;
  }
  if (_playing) {
    _startUsec = playbackPosition(nowNs);
    _startNs = nowNs;
  }
  _rate = rate;
}

double Timeline::playbackPosition(qint64 nowNs) const {
  return _startUsec + (nowNs - _startNs) / 1000.0 * _rate;
}

Timeline::Updates Timeline::advance(qint64 nowNs) {
  if (!_playing) {
    return {};
  }
  const auto& events = _log.transitions;
  const auto end = events.begin() + _window.lastRow + 1;
  const auto goal = std::min(static_cast<double>(std::prev(end)->timeUsec),
                             playbackPosition(nowNs));
  const auto next = std::upper_bound(events.begin() + _row, end, goal,
                                     [](double time, const Transition& event) {
                                       return time < event.timeUsec;
                                     });
  auto changes = moveToRow(static_cast<int>(next - events.begin()) - 1);
  if (next == end) {
    _startUsec = goal;
    _playing = false;
  }
  return changes;
}

}  // namespace Replay
