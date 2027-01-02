#include <jni.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "ghostty_union_mobile_core/FileTransferBridge.h"
#include "ghostty_union_mobile_core/ProtoBridge.h"
#include "ghostty_union_mobile_core/TerminalBridge.h"

namespace {

using namespace ghostty_union;
using namespace ghostty_union::mobile_core;

std::string fromJString(JNIEnv *env, jstring s) {
    if (!s) return {};
    const char *chars = env->GetStringUTFChars(s, nullptr);
    if (!chars) return {};
    std::string out(chars);
    env->ReleaseStringUTFChars(s, chars);
    return out;
}

std::vector<uint8_t> fromJByteArray(JNIEnv *env, jbyteArray arr) {
    if (!arr) return {};
    const jsize len = env->GetArrayLength(arr);
    if (len <= 0) return {};
    std::vector<uint8_t> out(static_cast<size_t>(len));
    env->GetByteArrayRegion(arr, 0, len, reinterpret_cast<jbyte *>(out.data()));
    return out;
}

jbyteArray toJByteArray(JNIEnv *env, std::span<const uint8_t> data) {
    jbyteArray out = env->NewByteArray(static_cast<jsize>(data.size()));
    if (!out) return nullptr;
    if (!data.empty()) {
        env->SetByteArrayRegion(out, 0, static_cast<jsize>(data.size()),
                                reinterpret_cast<const jbyte *>(data.data()));
    }
    return out;
}

jobjectArray toJStringArray(JNIEnv *env, const std::vector<std::string> &items) {
    jclass str_cls = env->FindClass("java/lang/String");
    jobjectArray arr = env->NewObjectArray(static_cast<jsize>(items.size()), str_cls, nullptr);
    for (size_t i = 0; i < items.size(); ++i) {
        jstring js = env->NewStringUTF(items[i].c_str());
        env->SetObjectArrayElement(arr, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    env->DeleteLocalRef(str_cls);
    return arr;
}

void appendU32Le(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void appendU64Le(std::vector<uint8_t> &out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

void appendLenBytesLe(std::vector<uint8_t> &out, std::span<const uint8_t> bytes) {
    appendU32Le(out, static_cast<uint32_t>(bytes.size()));
    if (!bytes.empty()) out.insert(out.end(), bytes.begin(), bytes.end());
}

void appendLenStrLe(std::vector<uint8_t> &out, std::string_view s) {
    appendLenBytesLe(out, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(s.data()), s.size()));
}

} // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeParsePairingUri(
    JNIEnv *env, jobject, jstring juri, jboolean allow_loopback) {
    auto uri = fromJString(env, juri);
    auto res = parsePairingUriBridge(uri, allow_loopback == JNI_TRUE);
    proto::secureZero(uri.data(), uri.size());
    if (!res) return nullptr;
    auto &v = res.value();
    jobjectArray arr = toJStringArray(
        env, {v.relay_url, v.admit_hex64, v.host_pub_b64url, v.room_secret_b64url, v.host_name,
              v.direct_endpoint});
    return arr;
}

JNIEXPORT jobjectArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeGenerateKeypair(
    JNIEnv *env, jobject) {
    auto res = generateClientKeypairBridge();
    if (!res) return nullptr;
    return toJStringArray(env, {res.value().private_key_b64url, res.value().public_key_b64url});
}

JNIEXPORT jobjectArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeDeriveRoom(
    JNIEnv *env, jobject, jstring jsecret, jlong epoch) {
    if (epoch < 0) return nullptr;
    auto secret = fromJString(env, jsecret);
    auto res = deriveRoomBridge(secret, static_cast<uint64_t>(epoch));
    proto::secureZero(secret.data(), secret.size());
    if (!res) return nullptr;
    jobjectArray out = toJStringArray(env, {res.value().room_id, res.value().room_token});
    proto::secureZero(res.value().room_token.data(), res.value().room_token.size());
    return out;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeVerifyRotatePrepare(
    JNIEnv *env, jobject, jstring jsecret, jlong current_epoch,
    jlong next_epoch, jstring jnext_room_id, jstring jnext_room_token) {
    if (current_epoch < 0 || next_epoch < 0) return JNI_FALSE;
    auto secret = fromJString(env, jsecret);
    auto rid = fromJString(env, jnext_room_id);
    auto rtok = fromJString(env, jnext_room_token);
    auto res = verifyRotatePrepareBridge(secret, static_cast<uint64_t>(current_epoch),
                                         static_cast<uint64_t>(next_epoch), rid, rtok);
    proto::secureZero(secret.data(), secret.size());
    proto::secureZero(rtok.data(), rtok.size());
    return res.ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jlong JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeNoiseCreate(
    JNIEnv *env, jobject, jstring jpriv, jstring jhost_pub) {
    auto priv = fromJString(env, jpriv);
    auto pub = fromJString(env, jhost_pub);
    auto res = MobileNoiseSession::create(priv, pub);
    proto::secureZero(priv.data(), priv.size());
    if (!res) return 0;
    return reinterpret_cast<jlong>(res.value().release());
}

JNIEXPORT void JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeNoiseDestroy(
    JNIEnv *, jobject, jlong handle) {
    delete reinterpret_cast<MobileNoiseSession *>(handle);
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeNoiseStartXX(
    JNIEnv *env, jobject, jlong handle) {
    auto *s = reinterpret_cast<MobileNoiseSession *>(handle);
    if (!s) return nullptr;
    auto r = s->startXX();
    return r ? toJByteArray(env, r.value()) : nullptr;
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeNoiseStartIK(
    JNIEnv *env, jobject, jlong handle) {
    auto *s = reinterpret_cast<MobileNoiseSession *>(handle);
    if (!s) return nullptr;
    auto r = s->startIK();
    return r ? toJByteArray(env, r.value()) : nullptr;
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeNoiseEncrypt(
    JNIEnv *env, jobject, jlong handle, jbyteArray jinner) {
    auto *s = reinterpret_cast<MobileNoiseSession *>(handle);
    if (!s) return nullptr;
    auto inner = fromJByteArray(env, jinner);
    auto r = s->encryptInnerFrame(inner);
    return r ? toJByteArray(env, r.value()) : nullptr;
}

// Encodes step result as: [u8 flags][u32le outLen][outBytes][u32le inLen][inBytes].
// flags: bit0=handshake_completed, bit1=promoted_pending, bit2=has_active_transport.
JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeNoiseHandleOuter(
    JNIEnv *env, jobject, jlong handle, jbyteArray jouter) {
    auto *s = reinterpret_cast<MobileNoiseSession *>(handle);
    if (!s) return nullptr;
    auto outer = fromJByteArray(env, jouter);
    auto r = s->handleOuterMessage(outer);
    if (!r) return nullptr;

    const auto &st = r.value();
    uint8_t flags = 0;
    if (st.handshake_completed) flags |= 0x01u;
    if (st.promoted_pending) flags |= 0x02u;
    if (st.has_active_transport) flags |= 0x04u;

    const auto &ob = st.outbound_outer;
    const auto &ib = st.inner_frame;
    std::vector<uint8_t> packed;
    packed.reserve(9 + (ob ? ob->size() : 0) + (ib ? ib->size() : 0));
    packed.push_back(flags);
    appendU32Le(packed, static_cast<uint32_t>(ob ? ob->size() : 0));
    if (ob && !ob->empty()) packed.insert(packed.end(), ob->begin(), ob->end());
    appendU32Le(packed, static_cast<uint32_t>(ib ? ib->size() : 0));
    if (ib && !ib->empty()) packed.insert(packed.end(), ib->begin(), ib->end());
    return toJByteArray(env, packed);
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeDecompressDelta(
    JNIEnv *env, jobject, jbyteArray jdata, jint codec) {
    if (codec < 0 || codec > 255) return nullptr;
    auto data = fromJByteArray(env, jdata);
    auto r = decompressDeltaBridge(data, static_cast<uint8_t>(codec));
    return r ? toJByteArray(env, r.value()) : nullptr;
}

JNIEXPORT jlong JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeSnapshotAssemblerCreate(
    JNIEnv *, jobject) {
    return reinterpret_cast<jlong>(new MobileSnapshotAssembler());
}

JNIEXPORT void JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeSnapshotAssemblerDestroy(
    JNIEnv *, jobject, jlong handle) {
    delete reinterpret_cast<MobileSnapshotAssembler *>(handle);
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeSnapshotAssemblerBegin(
    JNIEnv *env, jobject, jlong handle, jstring jpane_id, jlong seq,
    jint format, jint codec, jstring jvt_version) {
    auto *a = reinterpret_cast<MobileSnapshotAssembler *>(handle);
    if (!a || seq < 0 || format < 0 || format > 1 || codec < 0 || codec > 255) return JNI_FALSE;
    proto::PaneSnapshotBeginFrame f;
    f.pane_id = fromJString(env, jpane_id);
    f.snapshot_seq = static_cast<uint64_t>(seq);
    f.format = static_cast<proto::SnapshotFormat>(format);
    f.codec = static_cast<proto::CompressionCodec>(codec);
    f.ghostty_vt_version = fromJString(env, jvt_version);
    return a->begin(f).ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeSnapshotAssemblerFeed(
    JNIEnv *env, jobject, jlong handle, jstring jpane_id, jlong seq,
    jint chunk_index, jbyteArray jdata) {
    auto *a = reinterpret_cast<MobileSnapshotAssembler *>(handle);
    if (!a || seq < 0 || chunk_index < 0) return JNI_FALSE;
    proto::PaneSnapshotChunkFrame f;
    f.pane_id = fromJString(env, jpane_id);
    f.snapshot_seq = static_cast<uint64_t>(seq);
    f.chunk_index = static_cast<uint32_t>(chunk_index);
    f.data = fromJByteArray(env, jdata);
    return a->feedChunk(f).ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeSnapshotAssemblerFinish(
    JNIEnv *env, jobject, jlong handle, jstring jpane_id, jlong seq,
    jbyteArray jsha256, jlong uncompressed_size) {
    auto *a = reinterpret_cast<MobileSnapshotAssembler *>(handle);
    if (!a || seq < 0 || uncompressed_size < 0) return nullptr;
    auto sha = fromJByteArray(env, jsha256);
    if (sha.size() != proto::kSha256Bytes) return nullptr;
    proto::PaneSnapshotEndFrame f;
    f.pane_id = fromJString(env, jpane_id);
    f.snapshot_seq = static_cast<uint64_t>(seq);
    std::memcpy(f.uncompressed_sha256.data(), sha.data(), proto::kSha256Bytes);
    f.uncompressed_size = static_cast<uint64_t>(uncompressed_size);
    auto r = a->finish(f);
    return r ? toJByteArray(env, r.value().payload) : nullptr;
}

JNIEXPORT jlong JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalCreate(
    JNIEnv *, jobject, jint cols, jint rows) {
    if (cols <= 0 || cols > 65535 || rows <= 0 || rows > 65535) return 0;
    auto t = std::make_unique<TerminalBridge>();
    if (!t->initialize(static_cast<uint16_t>(cols), static_cast<uint16_t>(rows)).ok()) return 0;
    return reinterpret_cast<jlong>(t.release());
}

JNIEXPORT void JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalDestroy(
    JNIEnv *, jobject, jlong handle) {
    delete reinterpret_cast<TerminalBridge *>(handle);
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalFeedVt(
    JNIEnv *env, jobject, jlong handle, jbyteArray jbytes) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t) return JNI_FALSE;
    auto bytes = fromJByteArray(env, jbytes);
    return t->feedVtBytes(bytes).ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalApplyBinarySnapshot(
    JNIEnv *env, jobject, jlong handle, jbyteArray jbytes) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t) return JNI_FALSE;
    auto bytes = fromJByteArray(env, jbytes);
    return t->applyBinarySnapshot(bytes).ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalApplyFormatterSnapshot(
    JNIEnv *env, jobject, jlong handle, jbyteArray jbytes, jint cols, jint rows) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t || cols < 0 || cols > 65535 || rows < 0 || rows > 65535) return JNI_FALSE;
    auto bytes = fromJByteArray(env, jbytes);
    return t->applyFormatterSnapshot(bytes, static_cast<uint16_t>(cols),
                                     static_cast<uint16_t>(rows)).ok()
               ? JNI_TRUE
               : JNI_FALSE;
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalEncodePaste(
    JNIEnv *env, jobject, jlong handle, jstring jtext, jboolean allow_unsafe) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t) return nullptr;
    auto text = fromJString(env, jtext);
    auto r = t->encodePaste(text, allow_unsafe == JNI_TRUE);
    return r ? toJByteArray(env, r.value()) : nullptr;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalResize(
    JNIEnv *, jobject, jlong handle, jint cols, jint rows) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t || cols <= 0 || cols > 65535 || rows <= 0 || rows > 65535) return JNI_FALSE;
    return t->resize(static_cast<uint16_t>(cols), static_cast<uint16_t>(rows)).ok()
               ? JNI_TRUE
               : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalScrollDelta(
    JNIEnv *, jobject, jlong handle, jint delta_lines) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t) return JNI_FALSE;
    return t->scrollViewportDelta(delta_lines).ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalScrollToBottom(
    JNIEnv *, jobject, jlong handle) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t) return JNI_FALSE;
    return t->scrollToBottom().ok() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalCompressSupported(
    JNIEnv *, jobject, jlong handle) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    return (t && t->isCompressHistorySupported()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalEncodeMouseEvent(
    JNIEnv *env, jobject, jlong handle, jint action, jint button,
    jint col, jint row, jint mods) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t || action < 0 || action > 255 || button < 0 || button > 255 ||
        col < 0 || col > 65535 || row < 0 || row > 65535 ||
        mods < 0 || mods > 65535) {
        return nullptr;
    }
    auto r = t->encodeMouseEvent(static_cast<uint8_t>(action),
                                 static_cast<uint8_t>(button),
                                 static_cast<uint16_t>(col),
                                 static_cast<uint16_t>(row),
                                 static_cast<uint16_t>(mods));
    return r ? toJByteArray(env, r.value()) : nullptr;
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeTerminalPackRenderFrame(
    JNIEnv *env, jobject, jlong handle) {
    auto *t = reinterpret_cast<TerminalBridge *>(handle);
    if (!t) return nullptr;
    auto r = t->packRenderFrame();
    return r ? toJByteArray(env, r.value()) : nullptr;
}

JNIEXPORT jlong JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeFileReceiverCreate(
    JNIEnv *, jobject) {
    return reinterpret_cast<jlong>(new MobileFileReceiver());
}

JNIEXPORT void JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeFileReceiverDestroy(
    JNIEnv *, jobject, jlong handle) {
    delete reinterpret_cast<MobileFileReceiver *>(handle);
}

JNIEXPORT void JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeFileReceiverReset(
    JNIEnv *, jobject, jlong handle) {
    auto *rx = reinterpret_cast<MobileFileReceiver *>(handle);
    if (rx) rx->resetAll();
}

JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeFileReceiverOnOffer(
    JNIEnv *env, jobject, jlong handle, jstring jtid, jlong req_id,
    jstring jname, jstring jmime, jlong uncompressed_size, jint codec, jbyteArray jsha) {
    auto *rx = reinterpret_cast<MobileFileReceiver *>(handle);
    if (!rx || uncompressed_size < 0 || codec < 0 || codec > 255) return nullptr;
    auto sha = fromJByteArray(env, jsha);
    if (sha.size() != proto::kSha256Bytes) return nullptr;
    proto::FileOfferFrame offer;
    offer.transfer_id = fromJString(env, jtid);
    offer.request_id = static_cast<uint64_t>(req_id);
    offer.filename = fromJString(env, jname);
    offer.mime_type = fromJString(env, jmime);
    offer.uncompressed_size = static_cast<uint64_t>(uncompressed_size);
    offer.codec = static_cast<proto::CompressionCodec>(codec);
    std::memcpy(offer.uncompressed_sha256.data(), sha.data(), proto::kSha256Bytes);
    const auto ack = rx->handleOffer(offer);
    auto enc = encodeFileAckBridge(ack.transfer_id, ack.status, ack.next_chunk_index, ack.reason);
    return enc ? toJByteArray(env, enc.value()) : nullptr;
}

// Packs: [u8 completed][u32le ackLen][ackBytes][u32le idLen][id][u64le reqId][u32le nameLen][name][u32le mimeLen][mime][u32le payloadLen][payload]
JNIEXPORT jbyteArray JNICALL
Java_com_ghosttyunion_android_nativebridge_NativeBridge_nativeFileReceiverOnChunk(
    JNIEnv *env, jobject, jlong handle, jstring jtid, jint chunk_index,
    jboolean is_last, jbyteArray jdata) {
    auto *rx = reinterpret_cast<MobileFileReceiver *>(handle);
    if (!rx || chunk_index < 0) return nullptr;
    proto::FileChunkFrame chunk;
    chunk.transfer_id = fromJString(env, jtid);
    chunk.chunk_index = static_cast<uint32_t>(chunk_index);
    chunk.is_last = (is_last == JNI_TRUE);
    chunk.data = fromJByteArray(env, jdata);
    auto step = rx->handleChunk(chunk);
    auto ack_enc = encodeFileAckBridge(
        step.ack.transfer_id, step.ack.status, step.ack.next_chunk_index, step.ack.reason);
    if (!ack_enc) return nullptr;

    std::vector<uint8_t> packed;
    packed.reserve(1 + 4 + ack_enc.value().size() + (step.completed ? step.completed->bytes.size() + 64 : 0));
    packed.push_back(step.completed.has_value() ? 1u : 0u);
    appendLenBytesLe(packed, ack_enc.value());
    if (step.completed.has_value()) {
        appendLenStrLe(packed, step.completed->transfer_id);
        appendU64Le(packed, step.completed->request_id);
        appendLenStrLe(packed, step.completed->filename);
        appendLenStrLe(packed, step.completed->mime_type);
        appendLenBytesLe(packed, step.completed->bytes);
    }
    return toJByteArray(env, packed);
}

} // extern "C"
