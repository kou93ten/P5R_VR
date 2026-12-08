#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace p5rvr::trace {

template<class T,size_t Capacity> class TraceQueue {
    static_assert(Capacity>=2 && (Capacity&(Capacity-1))==0);
    static_assert(Capacity<(uint64_t{1}<<63));
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    struct Slot {std::atomic<uint64_t> sequence{};T value{};};
    struct alignas(64) ProducerCursor {
        std::atomic<uint64_t> value{};
        std::array<std::byte,64-sizeof(std::atomic<uint64_t>)> padding{};
    };
    struct alignas(64) ConsumerCursor {
        uint64_t value{};
        std::array<std::byte,64-sizeof(uint64_t)> padding{};
    };

    __declspec(noinline) static Slot* allocate(size_t count) { return new Slot[count]; }
    std::unique_ptr<Slot[]> slots_{allocate(Capacity)};
    ProducerCursor enqueue_{};
    ConsumerCursor dequeue_{};
    static int64_t difference(uint64_t a,uint64_t b) noexcept {
        return std::bit_cast<int64_t>(a-b);
    }
public:
    static constexpr size_t capacity=Capacity;
    explicit TraceQueue(uint64_t initial=0) {
        enqueue_.value.store(initial,std::memory_order_relaxed);dequeue_.value=initial;
        for(size_t i=0;i<Capacity;++i){
            const auto ticket=initial+i;
            slots_[ticket&(Capacity-1)].sequence.store(ticket,std::memory_order_relaxed);
        }
    }
    TraceQueue(const TraceQueue&)=delete;
    TraceQueue& operator=(const TraceQueue&)=delete;
    bool try_push(const T& value) noexcept {
        auto ticket=enqueue_.value.load(std::memory_order_relaxed);
        for(;;){
            auto& slot=slots_[ticket&(Capacity-1)];
            const auto delta=difference(slot.sequence.load(std::memory_order_acquire),ticket);
            if(delta==0){
                if(enqueue_.value.compare_exchange_weak(ticket,ticket+1,std::memory_order_relaxed)){
                    slot.value=value;
                    slot.sequence.store(ticket+1,std::memory_order_release);
                    return true;
                }
            }else if(delta<0)return false;
            else ticket=enqueue_.value.load(std::memory_order_relaxed);
        }
    }
    bool try_pop(T& value) noexcept {
        auto& slot=slots_[dequeue_.value&(Capacity-1)];
        if(difference(slot.sequence.load(std::memory_order_acquire),dequeue_.value+1)!=0)return false;
        value=slot.value;
        slot.sequence.store(dequeue_.value+Capacity,std::memory_order_release);
        ++dequeue_.value;
        return true;
    }
};
}
