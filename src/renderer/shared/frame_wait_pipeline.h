#pragma once
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace p5rvr {

template<class Result> class FrameWaitPipeline {
  struct Shared {
    std::mutex mutex;
    std::condition_variable wake;
    std::function<Result()> wait;
    std::optional<Result> result;
    std::exception_ptr error;
    bool requested{}, busy{}, stopping{}, finished{};
  };
  std::shared_ptr<Shared> shared_;
  std::thread worker_;
public:
  explicit FrameWaitPipeline(std::function<Result()> wait):shared_(std::make_shared<Shared>()) {
    shared_->wait=std::move(wait);
    worker_=std::thread([s=shared_]{
      std::unique_lock lock(s->mutex);
      for(;;){
        s->wake.wait(lock,[&]{return s->requested||s->stopping;});
        if(!s->requested)break;
        s->requested=false;lock.unlock();
        std::optional<Result> result;std::exception_ptr error;
        try{result=s->wait();}catch(...){error=std::current_exception();}
        lock.lock();s->result=std::move(result);s->error=error;s->busy=false;s->wake.notify_all();
        if(s->stopping)break;
      }
      s->finished=true;s->wake.notify_all();
    });
  }
  FrameWaitPipeline(const FrameWaitPipeline&)=delete;
  FrameWaitPipeline& operator=(const FrameWaitPipeline&)=delete;
  ~FrameWaitPipeline(){if(!finish(std::chrono::milliseconds(2000)))worker_.detach();}
  void request(){
    auto& s=*shared_;std::lock_guard lock(s.mutex);
    if(s.stopping||s.busy||s.result||s.error)throw std::logic_error("Duplicate frame-wait ticket");
    s.busy=s.requested=true;s.wake.notify_all();
  }
  std::optional<Result> take(std::chrono::milliseconds timeout){
    auto& s=*shared_;std::unique_lock lock(s.mutex);
    if(!s.wake.wait_for(lock,timeout,[&]{return s.result||s.error||s.finished;}))return {};
    if(s.error){auto error=std::exchange(s.error,{});std::rethrow_exception(error);}
    auto result=std::move(s.result);s.result.reset();return result;
  }
  bool finish(std::chrono::milliseconds timeout) noexcept {
    if(!worker_.joinable())return true;
    auto& s=*shared_;std::unique_lock lock(s.mutex);s.stopping=true;s.wake.notify_all();
    if(!s.wake.wait_for(lock,timeout,[&]{return s.finished;}))return false;
    lock.unlock();worker_.join();return true;
  }
};
}
