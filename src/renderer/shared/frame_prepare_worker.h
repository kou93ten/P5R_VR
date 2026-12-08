#pragma once
#include "src/renderer/shared/frame_replay.h"
#include "src/renderer/shared/frame_timeline.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <optional>
#include <mutex>
#include <thread>
#include <stdexcept>
namespace p5rvr {

class FramePrepareWorker {
public:
    using Action=std::function<void(FrameReplay&)>;
    enum class Role {Prepare,Retirement};
    explicit FramePrepareWorker(Action action=[](FrameReplay& graph){graph.record_eye_commands();},Role role=Role::Prepare):action_(std::move(action)),thread_([this,role]{SetThreadDescription(GetCurrentThread(),role==Role::Retirement?L"P5R VR scene retirement":L"P5R VR eye preparation");run();}){}
    ~FramePrepareWorker(){{std::lock_guard lock(mutex_);stopping_=true;}ready_.notify_one();thread_.join();}
    std::future<std::unique_ptr<FrameReplay>> submit(std::unique_ptr<FrameReplay> graph){
        return enqueue(std::move(graph),false);
    }
    std::future<std::unique_ptr<FrameReplay>> retire(std::unique_ptr<FrameReplay> completed){return enqueue(std::move(completed),true);}

    std::optional<std::future<std::unique_ptr<FrameReplay>>> try_retire(std::unique_ptr<FrameReplay>& graph){
        std::unique_lock lock(mutex_);if(stopping_||jobs_.size()>=4)return std::nullopt;
        Job job;job.retiring=true;auto result=job.result.get_future();

        jobs_.push_back(std::move(job));jobs_.back().graph=std::move(graph);
        lock.unlock();ready_.notify_one();return result;
    }
private:
    struct Job{std::unique_ptr<FrameReplay> graph;std::promise<std::unique_ptr<FrameReplay>> result;bool retiring{};};
    std::future<std::unique_ptr<FrameReplay>> enqueue(std::unique_ptr<FrameReplay> graph,bool retire){Job job;job.graph=std::move(graph);job.retiring=retire;auto result=job.result.get_future();{std::lock_guard lock(mutex_);if(stopping_||jobs_.size()>=4)throw std::runtime_error("eye worker backpressure");jobs_.push_back(std::move(job));}ready_.notify_one();return result;}
    void run(){for(;;){Job job;{std::unique_lock lock(mutex_);ready_.wait(lock,[&]{return stopping_||!jobs_.empty();});if(jobs_.empty())return;job=std::move(jobs_.front());jobs_.pop_front();}try{if(job.retiring){timeline::Scope timed("Retire completed scene");job.graph.reset();}else{timeline::Scope timed("Prepare eye command list");action_(*job.graph);}job.result.set_value(std::move(job.graph));}catch(...){job.result.set_exception(std::current_exception());}}}
    Action action_;std::mutex mutex_;std::condition_variable ready_;bool stopping_{};
    std::deque<Job> jobs_;std::thread thread_;
};
}
