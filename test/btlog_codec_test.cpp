#include "bt_editor/btlog_codec.h"

#include <gtest/gtest.h>

namespace {
TEST(BtLogCodecTest, readsAndWritesTheFileLogger2Header) {
  constexpr auto xml = "<root/>";
  constexpr qint64 epoch = 0x1122334455667788;
  const auto expected = QByteArray("BTCPP4-FileLogger2") +
                        QByteArray::fromHex("0107000000") + xml +
                        QByteArray::fromHex("8877665544332211");
  EXPECT_EQ(BtLog::writeHeader(xml, epoch), expected);
  const auto payload = QByteArray::fromHex("010203040506341202");
  const auto file = expected + payload;
  const auto header = BtLog::readHeader(file);
  EXPECT_EQ(header.treeXml, QByteArrayView(xml));
  EXPECT_EQ(header.epochUsec, epoch);
  EXPECT_EQ(header.records, QByteArrayView(payload));
}

TEST(BtLogCodecTest, decodesSixTimestampBytesAndRetainsRecordOrder) {
  const auto bytes =
      QByteArray::fromHex("010203040506341202000000000000785601");
  const BtLog::Transitions transitions(bytes);
  ASSERT_EQ(transitions.size(), 2);
  std::vector<BtLog::Transition> events;
  transitions.visit([](quint16 uid) { return uid == 0x1234 || uid == 0x5678; },
                    [&](BtLog::Transition event) { events.push_back(event); });
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0].timeUsec, 0x060504030201);
  EXPECT_EQ(events[0].uid, 0x1234);
  EXPECT_EQ(events[0].status, BT::NodeStatus::SUCCESS);
  EXPECT_EQ(events[1].timeUsec, 0);
  EXPECT_EQ(events[1].uid, 0x5678);
  EXPECT_EQ(events[1].status, BT::NodeStatus::RUNNING);
}

TEST(BtLogCodecTest, rejectsInvalidHeaderBoundaries) {
  const QByteArray magic("BTCPP4-FileLogger2");
  EXPECT_THROW(BtLog::readHeader(magic), std::runtime_error);
  EXPECT_THROW(BtLog::readHeader(
                   magic + QByteArray::fromHex("0201000000780000000000000000")),
               std::runtime_error);
  EXPECT_THROW(BtLog::readHeader(
                   magic + QByteArray::fromHex("0102000000780000000000000000")),
               std::runtime_error);
}
}  // namespace
