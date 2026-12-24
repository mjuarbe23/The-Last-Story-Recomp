#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <chrono>
namespace tls_vk_frame_intervals {
struct Stats {
 using Clock=std::chrono::steady_clock; Clock::time_point last{};bool seen=false;
 // Exact microsecond thresholds, count every XFB capture interval, not scanout.
 static constexpr std::array<uint64_t,8> upper{16667,25000,33334,40000,50000,66667,100000,250000};
 std::array<uint64_t,9> bins{};uint64_t samples=0,total=0,max=0;
 void add(uint64_t us){++samples;total+=us;max=std::max(max,us);++bins[size_t(std::lower_bound(upper.begin(),upper.end(),us)-upper.begin())];}
 void tick(Clock::time_point now=Clock::now()){if(seen)add(uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-last).count()));last=now;seen=true;}
};
}
