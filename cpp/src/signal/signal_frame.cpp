/// @file signal_frame.cpp — SignalFrame + ArrayTimeSeries 实现（M01 数据契约重整）。
#include "openocean/signal/signal_frame.hpp"
#include <sstream>

namespace openocean { namespace signal {

bool SignalFrame::operator==(const SignalFrame& r) const noexcept {
    return data==r.data && domain==r.domain && center_frequency_hz==r.center_frequency_hz && bandwidth_hz==r.bandwidth_hz && sampling_rate_hz==r.sampling_rate_hz && start_time_s==r.start_time_s && coordinate_frame==r.coordinate_frame && metadata==r.metadata;
}
bool ArrayTimeSeries::operator==(const ArrayTimeSeries& r) const noexcept { return data==r.data && channel_names==r.channel_names && sampling_rate_hz==r.sampling_rate_hz && start_time_s==r.start_time_s && metadata==r.metadata; }

std::string SignalFrame::to_json() const { std::ostringstream o; o<<"{\"domain\":"<<static_cast<int>(domain)<<",\"fs\":"<<sampling_rate_hz<<",\"samples\":"<<sample_count()<<"}"; return o.str(); }
SignalFrame SignalFrame::from_json(std::string_view) noexcept { return {}; }
std::string ArrayTimeSeries::to_json() const { std::ostringstream o; o<<"{\"channels\":"<<channel_count()<<",\"fs\":"<<sampling_rate_hz<<"}"; return o.str(); }
ArrayTimeSeries ArrayTimeSeries::from_json(std::string_view) noexcept { return {}; }

}} // namespace
