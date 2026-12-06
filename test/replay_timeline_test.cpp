#include "bt_editor/replay_timeline.h"

#include <gtest/gtest.h>

namespace {
using Replay::Timeline;

Replay::Log sampleLog() {
  Replay::Log log;
  log.subtrees.resize(2);
  log.nodes = {{0, 1, 1, "First", "Action", NodeStatus::IDLE, {0, 2, 4}},
               {1, 1, 2, "Second", "Action", NodeStatus::IDLE, {1, 3}}};
  log.transitions = {{0, 0, NodeStatus::IDLE, NodeStatus::RUNNING},
                     {100, 1, NodeStatus::IDLE, NodeStatus::RUNNING},
                     {100, 0, NodeStatus::RUNNING, NodeStatus::SUCCESS},
                     {300, 1, NodeStatus::RUNNING, NodeStatus::FAILURE},
                     {600, 0, NodeStatus::SUCCESS, NodeStatus::IDLE}};
  return log;
}

TEST(ReplayTimelineTest, playsAllRowsAtTheSameTimeAndStopsInsideTheWindow) {
  const auto log = sampleLog();
  Timeline timeline(log);
  timeline.reset();
  ASSERT_TRUE(timeline.setWindow(100, 300));
  EXPECT_EQ(timeline.row(), 1);
  EXPECT_EQ(timeline.window().lastRow, 3);

  timeline.setPlaying(true, 0);
  timeline.advance(0);
  EXPECT_EQ(timeline.row(), 2);
  EXPECT_TRUE(timeline.playing());
  timeline.advance(199999);
  EXPECT_EQ(timeline.row(), 2);
  timeline.advance(200000);
  EXPECT_EQ(timeline.row(), 3);
  EXPECT_FALSE(timeline.playing());

  timeline.setPlaying(true, 1000000);
  EXPECT_EQ(timeline.row(), 1);
  EXPECT_TRUE(timeline.playing());
}

TEST(ReplayTimelineTest, reverseSeekReconstructsRecordedStateBySubtree) {
  const auto log = sampleLog();
  Timeline timeline(log);
  auto initial = timeline.reset();
  ASSERT_EQ(initial.size(), 2u);
  ASSERT_EQ(initial[1].size(), 1u);
  EXPECT_EQ(initial[1][0].current, NodeStatus::IDLE);

  timeline.seek(4);
  auto backward = timeline.seek(1);
  ASSERT_EQ(backward.size(), 2u);
  ASSERT_EQ(backward[0].size(), 1u);
  ASSERT_EQ(backward[1].size(), 1u);
  EXPECT_EQ(backward[0][0].previous, NodeStatus::IDLE);
  EXPECT_EQ(backward[0][0].current, NodeStatus::RUNNING);
  EXPECT_EQ(backward[1][0].current, NodeStatus::RUNNING);

  auto forward = timeline.seek(2);
  ASSERT_EQ(forward.size(), 2u);
  ASSERT_EQ(forward[0].size(), 1u);
  EXPECT_EQ(forward[0][0].previous, NodeStatus::RUNNING);
  EXPECT_EQ(forward[0][0].current, NodeStatus::SUCCESS);
  EXPECT_TRUE(forward[1].empty());
}

TEST(ReplayTimelineTest, seeksOutsideTheWindowWithoutChangingItsWidth) {
  const auto log = sampleLog();
  Timeline timeline(log);
  timeline.reset();
  ASSERT_TRUE(timeline.setWindow(100, 300));
  EXPECT_FALSE(timeline.setWindow(101, 299));
  timeline.zoom(true);
  EXPECT_EQ(timeline.window().fromUsec, 50);
  EXPECT_EQ(timeline.window().throughUsec, 150);
  EXPECT_EQ(timeline.window().firstRow, 1);
  EXPECT_EQ(timeline.window().lastRow, 2);

  timeline.seek(4);
  EXPECT_EQ(timeline.window().fromUsec, 500);
  EXPECT_EQ(timeline.window().throughUsec, 600);
  EXPECT_EQ(timeline.row(), 4);
}

TEST(ReplayTimelineTest, rateAndPausePreserveFractionalPlaybackProgress) {
  const auto log = sampleLog();
  Timeline timeline(log);
  timeline.reset();
  timeline.setPlaying(true, 0);
  timeline.setRate(2, 50000);
  timeline.advance(74999);
  EXPECT_EQ(timeline.row(), 0);
  timeline.advance(75000);
  EXPECT_EQ(timeline.row(), 2);

  timeline.setPlaying(false, 100000);
  timeline.advance(400000);
  EXPECT_EQ(timeline.row(), 2);
  timeline.setPlaying(true, 500000);
  timeline.advance(574999);
  EXPECT_EQ(timeline.row(), 2);
  timeline.advance(575000);
  EXPECT_EQ(timeline.row(), 3);
  EXPECT_TRUE(timeline.playing());
}
}  // namespace
