#include "ghostty_union_mobile_core/FileTransferBridge.h"

#include <algorithm>
#include <utility>

namespace ghostty_union::mobile_core {

proto::FileAckFrame MobileFileReceiver::handleOffer(const proto::FileOfferFrame &offer) {
    if (!proto::isSafeRemoteFilename(offer.filename)) {
        return {offer.transfer_id, proto::FileAckStatus::Rejected, 0, "unsafe_filename"};
    }
    if (offer.uncompressed_size > proto::kMaxRemoteFileBytes) {
        return {offer.transfer_id, proto::FileAckStatus::Rejected, 0, "file_exceeds_16mib_limit"};
    }
    if (!proto::isSupportedCodec(static_cast<uint8_t>(offer.codec))) {
        return {offer.transfer_id, proto::FileAckStatus::Rejected, 0, "unsupported_codec"};
    }

    cancel(offer.transfer_id);
    if (active_.size() >= kMaxConcurrentTransfers) {
        active_.erase(active_.begin());
    }

    ActiveTransfer tx;
    tx.transfer_id = offer.transfer_id;
    tx.request_id = offer.request_id;
    tx.filename = offer.filename;
    tx.mime_type = offer.mime_type;
    tx.uncompressed_size = offer.uncompressed_size;
    tx.expected_sha256 = offer.uncompressed_sha256;

    auto init = tx.inflater.begin(static_cast<uint8_t>(offer.codec),
                                  static_cast<size_t>(proto::kMaxRemoteFileBytes));
    if (!init) {
        return {offer.transfer_id, proto::FileAckStatus::Rejected, 0, init.error().message};
    }

    active_.push_back(std::move(tx));
    return {offer.transfer_id, proto::FileAckStatus::Accept, 0, {}};
}

FileChunkStepResult MobileFileReceiver::handleChunk(const proto::FileChunkFrame &chunk) {
    FileChunkStepResult out;
    out.ack.transfer_id = chunk.transfer_id;
    out.ack.status = proto::FileAckStatus::Rejected;
    out.ack.next_chunk_index = 0;

    auto it = std::find_if(active_.begin(), active_.end(),
                           [&](const ActiveTransfer &tx) {
                               return tx.transfer_id == chunk.transfer_id;
                           });
    if (it == active_.end()) {
        out.ack.reason = "unknown_transfer_id";
        return out;
    }

    if (chunk.chunk_index != it->expected_chunk_index) {
        out.ack.reason = "chunk_index_mismatch";
        active_.erase(it);
        return out;
    }

    if (auto fed = it->inflater.feedChunk(chunk.data); !fed) {
        out.ack.reason = fed.error().message;
        active_.erase(it);
        return out;
    }

    it->received_compressed_bytes += chunk.data.size();
    ++it->expected_chunk_index;
    out.received_compressed_bytes = it->received_compressed_bytes;
    out.expected_uncompressed_bytes = it->uncompressed_size;

    if (!chunk.is_last) {
        out.ack.status = proto::FileAckStatus::ChunkAck;
        out.ack.next_chunk_index = it->expected_chunk_index;
        return out;
    }

    auto finished = it->inflater.finish(it->expected_sha256, it->uncompressed_size);
    if (!finished) {
        out.ack.reason = finished.error().message;
        active_.erase(it);
        return out;
    }

    CompletedRemoteFile done;
    done.transfer_id = std::move(it->transfer_id);
    done.request_id = it->request_id;
    done.filename = std::move(it->filename);
    done.mime_type = std::move(it->mime_type);
    done.bytes = std::move(finished.value());

    out.ack.status = proto::FileAckStatus::Completed;
    out.ack.next_chunk_index = it->expected_chunk_index;
    out.completed = std::move(done);
    active_.erase(it);
    return out;
}

void MobileFileReceiver::cancel(std::string_view transfer_id) {
    active_.erase(
        std::remove_if(active_.begin(), active_.end(),
                       [&](const ActiveTransfer &tx) {
                           return tx.transfer_id == transfer_id;
                       }),
        active_.end());
}

void MobileFileReceiver::resetAll() noexcept {
    active_.clear();
}

} // namespace ghostty_union::mobile_core
