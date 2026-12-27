#include "TestUtil.h"

#include <cstdint>
#include <string>
#include <vector>

#include "ghostty_union_proto/ResyncState.h"

using namespace ghostty_union::proto;
using namespace ghostty_union::proto::test;

namespace {

void testSeqRingBufferReplayAndOverflow() {
    SeqRingBuffer ring(kDefaultSeqRingCapacityBytes);
    PROTO_CHECK_EQ(ring.capacityBytes(), kDefaultSeqRingCapacityBytes);
    PROTO_CHECK_EQ(ring.latestSeq(), 0u);
    PROTO_CHECK(ring.canReplayFrom(0));
    auto empty_r = ring.replaySince(0);
    PROTO_CHECK_EQ(empty_r.status, ReplayStatus::UpToDate);
    PROTO_CHECK(empty_r.chunks.empty());

    // Append 3 small chunks.
    const std::vector<uint8_t> c1 = {'a', 'b'};
    const std::vector<uint8_t> c2 = {'c', 'd', 'e'};
    const std::vector<uint8_t> c3 = {'f'};
    PROTO_CHECK_EQ(ring.append(c1), 1u);
    PROTO_CHECK_EQ(ring.append(c2), 2u);
    PROTO_CHECK_EQ(ring.append(c3), 3u);
    PROTO_CHECK_EQ(ring.oldestBufferedSeq(), 1u);
    PROTO_CHECK_EQ(ring.bufferedBytes(), 6u);

    auto up_to_date = ring.replaySince(3);
    PROTO_CHECK_EQ(up_to_date.status, ReplayStatus::UpToDate);

    auto all3 = ring.replaySince(0);
    PROTO_CHECK_EQ(all3.status, ReplayStatus::DeltasAvailable);
    PROTO_CHECK_EQ(all3.chunks.size(), 3u);
    PROTO_CHECK(all3.chunks[0].bytes == c1);
    PROTO_CHECK(all3.chunks[1].bytes == c2);
    PROTO_CHECK(all3.chunks[2].bytes == c3);

    auto partial = ring.replaySince(1);
    PROTO_CHECK_EQ(partial.status, ReplayStatus::DeltasAvailable);
    PROTO_CHECK_EQ(partial.chunks.size(), 2u);
    PROTO_CHECK_EQ(partial.chunks[0].seq, 2u);

    // Future seq must force snapshot.
    PROTO_CHECK(!ring.canReplayFrom(4));
    PROTO_CHECK_EQ(ring.replaySince(4).status, ReplayStatus::SnapshotRequired);

    // Push 5 x 1 MiB chunks -> overflows 4 MiB cap and evicts seq 1..4.
    std::vector<uint8_t> one_mib(1024 * 1024, 0x41);
    for (int i = 0; i < 5; ++i) {
        one_mib[0] = static_cast<uint8_t>(i);
        ring.append(one_mib);
    }
    PROTO_CHECK(ring.bufferedBytes() <= kDefaultSeqRingCapacityBytes);
    PROTO_CHECK_EQ(ring.latestSeq(), 8u);
    PROTO_CHECK(!ring.canReplayFrom(0));
    PROTO_CHECK(!ring.canReplayFrom(3));
    PROTO_CHECK_EQ(ring.replaySince(3).status, ReplayStatus::SnapshotRequired);
    PROTO_CHECK(ring.canReplayFrom(4));
    auto post_evict = ring.replaySince(4);
    PROTO_CHECK_EQ(post_evict.status, ReplayStatus::DeltasAvailable);
    PROTO_CHECK_EQ(post_evict.chunks.size(), 4u);
    PROTO_CHECK_EQ(post_evict.chunks.front().seq, 5u);

    // Single chunk > capacity clears ring and advances latest_seq cleanly.
    std::vector<uint8_t> huge(kDefaultSeqRingCapacityBytes + 1, 0x77);
    const uint64_t huge_seq = ring.append(huge);
    PROTO_CHECK_EQ(huge_seq, 9u);
    PROTO_CHECK_EQ(ring.bufferedBytes(), 0u);
    PROTO_CHECK_EQ(ring.chunkCount(), 0u);
    PROTO_CHECK(!ring.canReplayFrom(8));
    PROTO_CHECK(ring.canReplayFrom(9));
}

void testInputDedupLedgerIdempotencyAndLru() {
    InputDedupLedger ledger(4);
    const InputDedupKey k_a1_p1{"dev-a", "inst-1", "123e4567-e89b-12d3-a456-426614174000"};
    const InputDedupKey k_a2_p1{"dev-a", "inst-2", "123e4567-e89b-12d3-a456-426614174000"};
    const InputDedupKey k_b1_p1{"dev-b", "inst-1", "123e4567-e89b-12d3-a456-426614174000"};
    const InputDedupKey k_b1_p2{"dev-b", "inst-1", "abcdef01-2345-6789-abcd-ef0123456789"};

    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a1_p1, 0), InputDedupDecision::InvalidSeq);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_a1_p1), 0u);

    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a1_p1, 1), InputDedupDecision::Accept);
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a1_p1, 1), InputDedupDecision::Duplicate);
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a1_p1, 5), InputDedupDecision::Accept);
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a1_p1, 4), InputDedupDecision::Duplicate);
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a1_p1, 5), InputDedupDecision::Duplicate);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_a1_p1), 5u);

    // Cold-start client restart uses fresh client_instance_id starting cleanly at 1.
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_a2_p1, 1), InputDedupDecision::Accept);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_a2_p1), 1u);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_a1_p1), 5u);

    PROTO_CHECK_EQ(ledger.checkAndRecord(k_b1_p1, 10), InputDedupDecision::Accept);
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_b1_p2, 20), InputDedupDecision::Accept);
    PROTO_CHECK_EQ(ledger.size(), 4u);

    // 5th distinct key evicts least-recently-used entry (k_a1_p1).
    const InputDedupKey k_c{"dev-c", "inst-1", "123e4567-e89b-12d3-a456-426614174000"};
    PROTO_CHECK_EQ(ledger.checkAndRecord(k_c, 1), InputDedupDecision::Accept);
    PROTO_CHECK_EQ(ledger.size(), 4u);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_a1_p1), 0u);

    // Revoking dev-b purges only dev-b entries.
    PROTO_CHECK_EQ(ledger.removeDevice("dev-b"), 2u);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_b1_p1), 0u);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_b1_p2), 0u);
    PROTO_CHECK_EQ(ledger.lastAppliedSeq(k_a2_p1), 1u);

    // Removing pane purges remaining entries for that pane.
    PROTO_CHECK_EQ(ledger.removePane("123e4567-e89b-12d3-a456-426614174000"), 2u);
    PROTO_CHECK_EQ(ledger.size(), 0u);
}

} // namespace

int main() {
    testSeqRingBufferReplayAndOverflow();
    testInputDedupLedgerIdempotencyAndLru();
    if (g_failures > 0) {
        std::cerr << "proto_resync_test: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "proto_resync_test: PASS\n";
    return 0;
}
