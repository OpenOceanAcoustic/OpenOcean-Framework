/// @file signal_frame.cpp — UnifiedSignalFrame + SignalHeader 实现（M01 统一格式）。
#include "openocean/signal/signal_frame.hpp"
#include <cstring>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>

namespace openocean { namespace signal {

// ===== SignalHeader =====
static void write_be32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v>>24)&0xFF)); out.push_back(static_cast<std::uint8_t>((v>>16)&0xFF));
    out.push_back(static_cast<std::uint8_t>((v>>8)&0xFF)); out.push_back(static_cast<std::uint8_t>(v&0xFF));
}
static void write_be64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    write_be32(out, static_cast<std::uint32_t>((v>>32)&0xFFFFFFFF));
    write_be32(out, static_cast<std::uint32_t>(v&0xFFFFFFFF));
}
static void write_float_be(std::vector<std::uint8_t>& out, float v) {
    std::uint32_t bits; std::memcpy(&bits,&v,4); write_be32(out,bits);
}
static std::uint32_t read_be32(const std::uint8_t* p) { return (static_cast<std::uint32_t>(p[0])<<24)|(static_cast<std::uint32_t>(p[1])<<16)|(static_cast<std::uint32_t>(p[2])<<8)|p[3]; }
static std::uint64_t read_be64(const std::uint8_t* p) { return (static_cast<std::uint64_t>(read_be32(p))<<32)|read_be32(p+4); }
static float read_float_be(const std::uint8_t* p) { std::uint32_t b=read_be32(p); float v; std::memcpy(&v,&b,4); return v; }

std::vector<std::uint8_t> SignalHeader::to_bytes() const noexcept {
    std::vector<std::uint8_t> out; out.reserve(kSignalHeaderSize);
    write_be32(out,magic); write_be32(out,version); write_be64(out,frame_id); write_be64(out,timestamp_ns);
    write_be32(out,sample_rate_hz); write_be32(out,channel_count); write_be32(out,samples_per_channel);
    write_be32(out,data_offset); write_be32(out,data_size_bytes); write_float_be(out,center_frequency_hz);
    write_float_be(out,bandwidth_hz); write_be32(out,channel_types_offset); write_be32(out,channel_types_count);
    write_be32(out,reserved);
    return out;
}
bool SignalHeader::from_bytes(std::span<const std::uint8_t, kSignalHeaderSize> bytes, SignalHeader& header) noexcept {
    auto* p=bytes.data(); header.magic=read_be32(p); if(header.magic!=kSignalFrameMagic) return false;
    header.version=read_be32(p+4); header.frame_id=read_be64(p+8); header.timestamp_ns=read_be64(p+16);
    header.sample_rate_hz=read_be32(p+24); header.channel_count=read_be32(p+28);
    header.samples_per_channel=read_be32(p+32); header.data_offset=read_be32(p+36); header.data_size_bytes=read_be32(p+40);
    header.center_frequency_hz=read_float_be(p+44); header.bandwidth_hz=read_float_be(p+48);
    header.channel_types_offset=read_be32(p+52); header.channel_types_count=read_be32(p+56); header.reserved=read_be32(p+60);
    return true;
}
bool SignalHeader::operator==(const SignalHeader& r) const noexcept {
    return magic==r.magic&&version==r.version&&frame_id==r.frame_id&&timestamp_ns==r.timestamp_ns&&sample_rate_hz==r.sample_rate_hz&&channel_count==r.channel_count&&samples_per_channel==r.samples_per_channel&&center_frequency_hz==r.center_frequency_hz&&bandwidth_hz==r.bandwidth_hz;
}

// ===== UnifiedSignalFrame =====
void UnifiedSignalFrame::set_header(std::uint32_t sr, std::uint32_t spc, std::uint64_t fid, std::uint64_t ts) {
    header_.sample_rate_hz=sr; header_.samples_per_channel=spc; header_.frame_id=fid; header_.timestamp_ns=ts;
}
void UnifiedSignalFrame::add_scalar_channel(ChannelType t) {
    channel_types_.push_back(t); header_.channel_count=static_cast<std::uint32_t>(channel_types_.size());
    header_.channel_types_count=header_.channel_count;
}
void UnifiedSignalFrame::add_vector_velocity_channels() {
    channel_types_.push_back(ChannelType::kVectorVelocityX);
    channel_types_.push_back(ChannelType::kVectorVelocityY);
    channel_types_.push_back(ChannelType::kVectorVelocityZ);
    header_.channel_count=static_cast<std::uint32_t>(channel_types_.size());
    header_.channel_types_count=header_.channel_count;
}
void UnifiedSignalFrame::add_vector_acceleration_channels() {
    channel_types_.push_back(ChannelType::kVectorAccelerationX);
    channel_types_.push_back(ChannelType::kVectorAccelerationY);
    channel_types_.push_back(ChannelType::kVectorAccelerationZ);
    header_.channel_count=static_cast<std::uint32_t>(channel_types_.size());
    header_.channel_types_count=header_.channel_count;
}
std::uint32_t UnifiedSignalFrame::component_count() const noexcept {
    std::uint32_t n=0; for(auto ct:channel_types_) n+=::openocean::signal::component_count(ct); return n;
}

std::vector<std::uint8_t> UnifiedSignalFrame::serialize() const {
    std::vector<std::uint8_t> out;
    // 1. 通道类型数组
    std::vector<std::uint8_t> ct_bytes; for(auto ct:channel_types_) ct_bytes.push_back(static_cast<std::uint8_t>(ct));
    // 2. 数据（double→字节）
    std::vector<std::uint8_t> data_bytes(data_.size()*8);
    std::memcpy(data_bytes.data(),data_.data(),data_.size()*8);
    // 3. 更新 header
    auto h=header_; h.channel_types_offset=kSignalHeaderSize; h.channel_types_count=static_cast<std::uint32_t>(channel_types_.size());
    h.data_offset=static_cast<std::uint32_t>(kSignalHeaderSize+ct_bytes.size());
    h.data_size_bytes=static_cast<std::uint32_t>(data_bytes.size());
    // 4. 序列化
    auto hb=h.to_bytes(); out.insert(out.end(),hb.begin(),hb.end());
    out.insert(out.end(),ct_bytes.begin(),ct_bytes.end());
    out.insert(out.end(),data_bytes.begin(),data_bytes.end());
    return out;
}
Result<UnifiedSignalFrame> UnifiedSignalFrame::deserialize(std::span<const std::uint8_t> bytes) noexcept {
    if(bytes.size()<kSignalHeaderSize) return Result<UnifiedSignalFrame>::Error(ErrorCode::kParseError,"数据过短");
    UnifiedSignalFrame f;
    std::span<const std::uint8_t, kSignalHeaderSize> hspan(bytes.data(),kSignalHeaderSize);
    if(!SignalHeader::from_bytes(hspan,f.header_)) return Result<UnifiedSignalFrame>::Error(ErrorCode::kParseError,"magic不匹配");
    // 读取通道类型
    auto ct_off=f.header_.channel_types_offset; auto ct_cnt=f.header_.channel_types_count;
    if(ct_off+ct_cnt>bytes.size()) return Result<UnifiedSignalFrame>::Error(ErrorCode::kParseError,"通道类型越界");
    for(std::uint32_t i=0;i<ct_cnt;++i) f.channel_types_.push_back(static_cast<ChannelType>(bytes[ct_off+i]));
    // 读取数据
    auto d_off=f.header_.data_offset; auto d_sz=f.header_.data_size_bytes;
    if(d_off+d_sz>bytes.size()) return Result<UnifiedSignalFrame>::Error(ErrorCode::kParseError,"数据越界");
    f.data_.resize(d_sz/8); std::memcpy(f.data_.data(),bytes.data()+d_off,d_sz);
    return Result<UnifiedSignalFrame>::Ok(std::move(f));
}

bool UnifiedSignalFrame::operator==(const UnifiedSignalFrame& r) const noexcept {
    return header_==r.header_&&channel_types_==r.channel_types_&&data_==r.data_&&metadata_==r.metadata_;
}
std::string UnifiedSignalFrame::to_json() const {
    nlohmann::json j;
    j["sr"] = header_.sample_rate_hz;
    j["ch"] = header_.channel_count;
    j["samples"] = header_.samples_per_channel;
    j["fid"] = header_.frame_id;
    j["timestamp_ns"] = header_.timestamp_ns;
    j["center_frequency_hz"] = header_.center_frequency_hz;
    j["bandwidth_hz"] = header_.bandwidth_hz;
    j["channel_types"] = nlohmann::json::array();
    for (auto channel_type : channel_types_) {
        j["channel_types"].push_back(static_cast<std::uint8_t>(channel_type));
    }
    j["data"] = data_;
    return j.dump();
}
UnifiedSignalFrame UnifiedSignalFrame::from_json(std::string_view json_text) noexcept {
    UnifiedSignalFrame frame;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return frame;
    frame.set_header(
        j.value("sr", frame.header_.sample_rate_hz),
        j.value("samples", frame.header_.samples_per_channel),
        j.value("fid", frame.header_.frame_id),
        j.value("timestamp_ns", frame.header_.timestamp_ns));
    frame.header_.center_frequency_hz = j.value("center_frequency_hz", frame.header_.center_frequency_hz);
    frame.header_.bandwidth_hz = j.value("bandwidth_hz", frame.header_.bandwidth_hz);
    if (auto it = j.find("channel_types"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            frame.channel_types_.push_back(static_cast<ChannelType>(item.get<std::uint8_t>()));
        }
        frame.header_.channel_count = static_cast<std::uint32_t>(frame.channel_types_.size());
        frame.header_.channel_types_count = frame.header_.channel_count;
    } else {
        frame.header_.channel_count = j.value("ch", frame.header_.channel_count);
        frame.header_.channel_types_count = frame.header_.channel_count;
    }
    if (auto it = j.find("data"); it != j.end() && it->is_array()) {
        frame.data_ = it->get<std::vector<double>>();
    }
    return frame;
}

}} // namespace
