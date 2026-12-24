#pragma once
// Wall-time instrumentation for the native window/consumer loop. Queue wait
// attribution samples the phase at each blocked submission, not a causal proof.
#include "tls_6e_trace.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstddef>
namespace tls_vk_cpu_profile {
using Clock=std::chrono::steady_clock;
inline uint64_t us(Clock::time_point from,Clock::time_point to=Clock::now()) noexcept {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(to-from).count());
}
enum Phase : unsigned {Other,Events,Input,Title,Poll,Records,Readback,Present,Queue,Idle,Modal,Fullscreen,Count};
inline constexpr std::array<const char*,Count> names={"other","events","input","title","poll","records","readback","present","queue","idle","pause_dialog","fullscreen"};
struct Period {uint64_t total=0,max=0,calls=0;void add(uint64_t n) noexcept {total+=n;if(n>max)max=n;++calls;}};
struct Profile {
    std::atomic<bool> enabled{false};
    std::atomic<unsigned> phase{Other};
    // Only the consumer thread writes stage durations. Multiple producer
    // calls may update these interval atomics without holding the queue lock.
    std::array<Period,Count> stages{};
    std::array<uint64_t,Count> child_us{};
    std::array<std::atomic<uint64_t>,Count> blocked_us{};
    std::atomic<uint64_t> attempts{0},timeouts{0},lock_us{0},room_us{0},max_wait_us{0};
    void submit(bool blocked,bool ok,unsigned p,uint64_t lock,uint64_t room) noexcept {
        ++attempts;if(!ok)++timeouts;lock_us+=lock;room_us+=room;
        if(blocked&&p<Count)blocked_us[p]+=room;
        const uint64_t total=lock+room;auto old=max_wait_us.load(std::memory_order_relaxed);
        while(old<total&&!max_wait_us.compare_exchange_weak(old,total,std::memory_order_relaxed)){}
    }
};
struct Scope {
    Profile& profile;Phase phase;bool active;unsigned parent=Other;uint64_t children=0;Clock::time_point start{};
    Scope(Profile& p,Phase s):profile(p),phase(s),active(p.enabled.load(std::memory_order_relaxed)){
        if(active){parent=profile.phase.exchange(s,std::memory_order_relaxed);children=profile.child_us[s];start=Clock::now();}
    }
    ~Scope(){if(active){const auto total=us(start);const auto nested=profile.child_us[phase]-children;profile.stages[phase].add(total>nested?total-nested:0);if(total>=100&&tls_6e_trace::active())tls_6e_trace::span(names[phase],uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(start.time_since_epoch()).count()),total);if(parent!=Other)profile.child_us[parent]+=total;profile.phase.store(parent,std::memory_order_relaxed);}}
};
}
