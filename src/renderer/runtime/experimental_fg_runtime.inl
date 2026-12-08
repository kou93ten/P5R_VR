XrRuntime::RenderedView xr_render_fg(void*,const XrRuntime::Frame&,UINT,ID3D11Texture2D*,DXGI_FORMAT);
std::wstring setting(const std::wstring&);

struct FgSceneView {
    FrameReplay* graph{};camera_driver::Applied camera{};
    uint64_t recording{},presentation{};bool frozen{};
    bool ready()const{return graph&&(frozen?graph->frozen_world_available():(graph->late_ui_available()&&bool(graph->fg_source())));}
};
FgSceneView fg_scene_view(bool panel){
    if(panel||(displayed&&(displayed->ui_only()||displayed->perspective_canvas()))){
        if(menuWorld&&menuWorld->frozen_world_available())return {menuWorld.get(),menuWorldCamera,menuWorldRecording,menuWorldPresentation,true};
        return {};
    }
    return {displayed.get(),displayedCamera,displayedRecording,displayedPresentation,false};
}
FrameGenerationSceneAdmission fg_scene_admission(bool panel,bool mono,bool alternating){
    const auto source=fg_scene_view(panel);
    return {bool(source.graph),displayed&&displayed->ui_only(),displayed&&displayed->perspective_canvas(),
        source.frozen||(source.graph&&source.graph->late_ui_available()),source.frozen||(source.graph&&bool(source.graph->fg_source())),
        panel,pendingRecenter,mono,alternating,source.frozen};
}
bool fgComposingRetained{},fgComposingPanel{};
void fg_restore_limit(){
    if(fgLimiter&&fgLimiter->owned()&&!fgLimiter->update(false))
        log("EXPERIMENTAL_FG native_limit_restore=FAILED profile_or_owner_changed=1");
}
void fg_leave_mode(){
    fgSourceContinuity.reset();fgSourceSuspended=false;
    if(xr)xr->request_interpolation_culling_ahead(0);
    fg_restore_limit();fgDelivery.reset();fgFrameReady=false;
    if(fgWasRendering){
        if(fgRender)fgRender->invalidate();
        if(reconstruction)reconstruction->invalidate_history();
        if(fsrReconstruction)fsrReconstruction->invalidate_history();
        fgWasRendering=false;
    }
}
#ifdef P5R_FRAME_FG_DEVELOPMENT
void fg_prepare_input_capture(){
    if(!fgInputCapture){MEMORYSTATUSEX memory{sizeof(memory)};require(GlobalMemoryStatusEx(&memory)!=0,"FG diagnostic memory policy");fgInputCapture=std::make_unique<FgInputCapture>(module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"fg-inputs",std::min<uint64_t>(2ull*1024*1024*1024,memory.ullAvailPhys/8));}
}
#endif
bool fg_prepare_runtime(const XrRuntime::Frame& tracked,const FgSceneView& source){
    const auto unavailable=[&](const char* reason){fgRuntimeReason=reason;fg_leave_mode();return false;};
    if(!fgFeatureRequested)return unavailable("DISABLED");
    if(fgFeatureFault.load())return unavailable("HARD_FAULT");
    if(GetTickCount64()<fgRetryAfter)return unavailable("RETRY_BACKOFF");

    if(!source.graph||tracked.monoscopic||tracked.alternating||tracked.renderMask!=3)return unavailable("SOURCE_MODE_UNAVAILABLE");
    if(!tracked.generationViewsKnown)return unavailable("GENERATION_POSES_UNAVAILABLE");
    if(tracked.deadlineQpc<=0||tracked.qpcFrequency<=0||tracked.predictedPeriod<=0)return unavailable("XR_CLOCK_UNAVAILABLE");
    const auto recorded=source.graph->presentation_extent(),guide=source.graph->render_extent(),submitted=xr->extent(0);

    const auto out=source.frozen?submitted:recorded;
    if(out.width!=submitted.width||out.height!=submitted.height)return unavailable("PRESENTATION_EXTENT_MISMATCH");
    bool directShared=true,asynchronous=true,prefetch=true,batchGeometry=true;
#ifdef P5R_FRAME_FG_DEVELOPMENT
    directShared=setting(L"FrameGenerationProofDirectShared")!=L"0";
    asynchronous=setting(L"FrameGenerationProofAsync")!=L"0";
    prefetch=setting(L"FrameGenerationProofPrefetch")!=L"0";
    batchGeometry=setting(L"FrameGenerationProofBatchGeometry")!=L"0";
#endif
    if(fgRender&&(fgDirectShared!=directShared||fgAsynchronous!=asynchronous||fgPrefetch!=prefetch||fgBatchGeometry!=batchGeometry)){fg_leave_mode();fgRender.reset();for(auto& image:fgComposed)image.Reset();}
    if(fgRender&&(fgResolutionGeneration!=tracked.resolutionGeneration||fgEyeSize.width!=out.width||fgEyeSize.height!=out.height||fgWorldSize.width!=guide.width||fgWorldSize.height!=guide.height)){
        fg_leave_mode();fgRender.reset();for(auto& image:fgComposed)image.Reset();
    }
    if(!fgRender){
        const auto memory=live_scene_memory(device);
        FgRenderSession::Config config;config.provider={{out,out},{guide,guide},false,true,fgRequestedMultiplier};
        config.provider.directShared=directShared;fgDirectShared=directShared;
        config.asynchronous=asynchronous;fgAsynchronous=asynchronous;
        config.prefetch=prefetch;fgPrefetch=prefetch;
        config.batchGeometry=batchGeometry;fgBatchGeometry=batchGeometry;
        config.backend=fgBackend;config.budgetBytes=memory.captureBytes;config.runtime=module_dir()/(fgBackend==FrameGenerationBackend::FSR31?L"fsr_fg31":L"dlss_fg");
        log("FG_MEMORY budget=%llu usage=%llu workspace_allowance=%llu source=AVAILABLE_DEVICE_MEMORY sdk_histories=RECHECKED_AFTER_CREATION",static_cast<unsigned long long>(memory.gpuBudget),static_cast<unsigned long long>(memory.gpuUsage),static_cast<unsigned long long>(config.budgetBytes));
        config.logs=std::filesystem::absolute(module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"experimental-fg");
#ifdef P5R_FRAME_FG_DEVELOPMENT
        fg_prepare_input_capture();config.inspectionUser=fgInputCapture.get();config.inspectEndpoint=+[](void* user,ID3D11DeviceContext* context,const FgRenderSession::EndpointInspection& input){static_cast<FgInputCapture*>(user)->inspect(context,input);};
#endif

        fg_resource_budget(fg_workspace_budget(config.provider.color,config.provider.guides,config.asynchronous,config.prefetch,config.budgetBytes).fits,"FG workspace preflight exceeds available device memory");
        auto candidate=std::make_unique<FgRenderSession>(device,config);
        const auto status=candidate->provider_status();
        log("EXPERIMENTAL_FG backend=%s",fgBackend==FrameGenerationBackend::FSR31?"AMD_FSR31":"NVIDIA_DLSS");
        log("EXPERIMENTAL_FG capability requested=%u supported=%u effective=%u usefulness=UNCONFIRMED",status.requestedMultiplier,status.supportedMultiplier,status.effectiveMultiplier);
        log("EXPERIMENTAL_FG transport=%s input_eyes=PRIVATE_OWNED fence_chain=TWO_WAY",directShared?"DIRECT_SHARED":"COPIED_PRIVATE");
        log("EXPERIMENTAL_FG scheduling=%s pending_groups_max=1 paired_sdk_hints=REQUIRED",asynchronous?"ASYNCHRONOUS":"SYNCHRONOUS");
        log("EXPERIMENTAL_FG endpoint_prefetch=%u",unsigned(asynchronous&&prefetch));
        log("EXPERIMENTAL_FG batched_geometry=%u immutable_input_cache=ENDPOINT_ONLY",unsigned(batchGeometry));
        if(status.effectiveMultiplier<=1){fgRuntimeReason="UNSUPPORTED_CAPABILITY";fgFeatureFault.store(true);log("EXPERIMENTAL_FG unsupported reason=%s ordinary_stereo=ACTIVE",status.reason.c_str());return false;}
        std::array<ComPtr<ID3D11Texture2D>,2> composed;
        for(auto& image:composed){D3D11_TEXTURE2D_DESC d{};d.Width=out.width;d.Height=out.height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;const auto result=device->CreateTexture2D(&d,nullptr,&image);if(result==E_OUTOFMEMORY)throw FrameGenerationResourceUnavailable("FG composition image allocation");require(SUCCEEDED(result),"FG composition image");}

        fgComposed=std::move(composed);fgRender=std::move(candidate);
        fgEyeSize=out;fgWorldSize=guide;fgResolutionGeneration=tracked.resolutionGeneration;
    }
    if(fgDisplayPeriod&&std::abs(static_cast<long double>(fgDisplayPeriod)-tracked.predictedPeriod)>std::max<long double>(1000,fgDisplayPeriod/1000)){
        fgDelivery.reset();fgRender->invalidate();if(reconstruction)reconstruction->invalidate_history();if(fsrReconstruction)fsrReconstruction->invalidate_history();
    }
    fgDisplayPeriod=tracked.predictedPeriod;fgRuntimeReason="READY";
    return true;
}
void fg_finish_render(const XrRuntime::Frame& tracked){
    if(!fgFrameReady){fg_leave_mode();return;}
    fgWasRendering=true;
    LARGE_INTEGER now{};QueryPerformanceCounter(&now);
    const long double reserve=std::min<long double>(1000000,tracked.predictedPeriod/10)*tracked.qpcFrequency/1000000000.L;
    const auto displayTime=std::max(tracked.predictedTime,fgRendered.time);
    const long double displayDeadline=tracked.deadlineQpc+static_cast<long double>(displayTime-tracked.predictedTime)*tracked.qpcFrequency/1000000000.L;
    const bool onTime=tracked.deadlineQpc>0&&tracked.qpcFrequency>0&&now.QuadPart+reserve<=displayDeadline;
    if(!onTime)++fgDeadlineMisses;
    const auto late=tracked.qpcFrequency>0?int64_t(std::max<long double>(0,(now.QuadPart-displayDeadline)*1000000000.L/tracked.qpcFrequency)):INT64_MAX;
    const auto status=fgRender->status();
    const bool usable=frame_generation_image_usable(fgRendered.time,displayTime,tracked.predictedPeriod,status.multiplier,late,std::max(status.sourceInterval,status.deliveryInterval));
    const auto action=fgDelivery.observe(usable,fgRender->status().phase!=0);
    if(action!=FrameGenerationDelivery::Action::Selected){

        fgUsingRealFallback=fgRender->select_real_fallback();
        fgFrameReady=fgUsingRealFallback;
        if(fgFrameReady){fgRendered=fgRender->rendered();++fgReusedPairs;}
        if(action==FrameGenerationDelivery::Action::Cooldown){
            fgRetryAfter=GetTickCount64()+5000;fg_restore_limit();
            log("EXPERIMENTAL_FG cooldown_ms=5000 reason=EXPIRED_INTERPOLATION_IMAGES real_endpoint_reused=%u",unsigned(fgUsingRealFallback));
        }
    }
    if(!fgFrameReady){fg_leave_mode();return;}
    if(!fgAutomaticCap||GetTickCount64()<fgRetryAfter){fg_restore_limit();return;}

    if(fgDelivery.acquire_cap()||(fgLimiter&&fgLimiter->owned())){
        if(!fgLimiter)fgLimiter=std::make_unique<NativeFrameRate>();
        const float target=frame_generation_base_rate(tracked.predictedPeriod,fgRender->status().multiplier);
        if(!fgLimiter->update(true,target)){
            fgRuntimeReason="NATIVE_LIMITER_UNAVAILABLE";fgFeatureFault.store(true);fg_restore_limit();
            fgUsingRealFallback=fgRender->select_real_fallback();fgFrameReady=fgUsingRealFallback;
            if(fgFrameReady)fgRendered=fgRender->rendered();
            log("EXPERIMENTAL_FG native_frame_limit=UNAVAILABLE real_endpoint_reused=%u",unsigned(fgUsingRealFallback));
        }
    }
}
#ifdef P5R_FRAME_FG_DEVELOPMENT
struct FgSubmissionTraceRow {uint64_t qpc{},submission{},imageTime{},endpoint{},epoch{};uint32_t phase{},repeated{},enabled{},pending{};};
struct FgSubmissionTrace {std::atomic<uint64_t> count{};std::array<FgSubmissionTraceRow,8192> rows;};
FgSubmissionTrace fgSubmissionTrace;

extern "C" __declspec(dllexport) const void* P5RDebugFgSubmissionTrace(){return &fgSubmissionTrace;}
static_assert(sizeof(FgSubmissionTraceRow)==56&&offsetof(FgSubmissionTrace,rows)==8);
#endif
void fg_record_submission(bool rendered,uint64_t before){
    static uint64_t actualGenerated{},actualReal{},actualRepeated{},windowStart{},windowGenerated{},windowReal{},windowRepeated{};
    const auto multiplier=fgFeatureRequested&&fgRender?fgRender->status().multiplier:1u;
    if(rendered&&xr->submitted()>before){
        if(fgFeatureRequested&&fgFrameReady&&fgRender&&fgRender->status().repeated)++actualRepeated;
        else if(fgFeatureRequested&&fgFrameReady&&fgRender&&fgRender->status().phase)++actualGenerated;
        else ++actualReal;
#ifdef P5R_FRAME_FG_DEVELOPMENT
        LARGE_INTEGER stamp{};QueryPerformanceCounter(&stamp);
        FgSubmissionTraceRow row;row.qpc=stamp.QuadPart;row.submission=xr->submitted();row.enabled=fgFeatureRequested;
        if(fgFeatureRequested&&fgFrameReady&&fgRender){const auto status=fgRender->status();row.imageTime=fgRendered.time;row.endpoint=status.evaluated;row.epoch=status.epoch;row.phase=status.phase;row.repeated=status.repeated;row.pending=status.pending;}
        const auto count=fgSubmissionTrace.count.load(std::memory_order_relaxed);fgSubmissionTrace.rows[count%8192]=row;fgSubmissionTrace.count.store(count+1,std::memory_order_release);
#endif
    }
    const auto now=GetTickCount64();
    if(!windowStart)windowStart=now;
    if(now-windowStart>=1000){
        const double seconds=double(now-windowStart)/1000;
        log("EXPERIMENTAL_FG submitted_real_pairs_s=%.3f submitted_generated_pairs_s=%.3f submitted_pairs_s=%.3f effective=%u runtime_hz=%.3f game_target_hz=%.3f cap_owned=%u reused_real_pairs=%llu deadline_misses=%llu fg_world_eyes=%llu duplicate_completed_pairs=%llu fg_enabled=%u repeated_pairs_s=%.3f",
        (actualReal-windowReal)/seconds,(actualGenerated-windowGenerated)/seconds,(actualReal+actualGenerated-windowReal-windowGenerated)/seconds,
        multiplier,fgObservedPeriod>0?1e9/double(fgObservedPeriod):0.,fgFeatureRequested&&fgObservedPeriod>0&&multiplier>1?frame_generation_base_rate(fgObservedPeriod,multiplier):0.f,unsigned(fgLimiter&&fgLimiter->owned()),static_cast<unsigned long long>(fgReusedPairs),static_cast<unsigned long long>(fgDeadlineMisses),static_cast<unsigned long long>(fgWorldEyeRenders),static_cast<unsigned long long>(fgDuplicatePairs),unsigned(fgFeatureRequested),(actualRepeated-windowRepeated)/seconds);
        if(fgFeatureRequested){
            const bool panel=fallbackImage&&(!displayed||sceneContinuity.needs_panel(now,lastVerifiedScene));
            const auto admission=fg_scene_admission(panel,monoscopicRendering,alternateEyeRendering);
            const auto provider=fgRender?fgRender->provider_status():DlssFrameGeneration::Status{};
            log("FG_DELIVERY backend=%s requested=%u supported=%u effective=%u active=%u admission=%s runtime_stage=%s hard_fault=%u retry_remaining_ms=%llu generated_in_window=%llu world_source=%s ui_reason=%s session_reason=%s provider_reason=%s",
                fgBackend==FrameGenerationBackend::FSR31?"AMD_FSR31":"NVIDIA_DLSS",fgRequestedMultiplier,provider.supportedMultiplier,provider.effectiveMultiplier,
                admission.eligible()&&fgFrameReady?multiplier:1u,FrameGenerationSceneAdmission::reason(admission.blocker()),fgRuntimeReason.c_str(),unsigned(fgFeatureFault.load()),
                static_cast<unsigned long long>(fgRetryAfter>now?fgRetryAfter-now:0),static_cast<unsigned long long>(actualGenerated-windowGenerated),
                fg_scene_view(panel).frozen?"RETAINED_FROZEN_WORLD":"LIVE_WORLD",displayed?displayed->late_ui_reason().c_str():"No graph",fgRender?fgRender->status().reason.c_str():"Not initialized",provider.reason.c_str());
            if(fgRender)fgRuntimeRecovery.healthy(fgRender->status().evaluated);
        }
        windowStart=now;windowGenerated=actualGenerated;windowReal=actualReal;windowRepeated=actualRepeated;
#ifdef P5R_FRAME_FG_DEVELOPMENT
        if(fgRender){const auto status=fgRender->status();log("FG_DEV history_cpu_pages=%llu history_gpu_patches=%llu position_dispatches=%llu evaluated_pairs=%llu generated_pairs=%llu bypassed_pairs=%llu source_interval_ms=%.3f reason=%s",static_cast<unsigned long long>(status.cpuHistoryPages),static_cast<unsigned long long>(status.gpuHistoryPatches),static_cast<unsigned long long>(status.positionDispatches),static_cast<unsigned long long>(status.evaluated),static_cast<unsigned long long>(status.generated),static_cast<unsigned long long>(status.bypassed),double(status.sourceInterval)*1e-6,status.reason.c_str());}
#endif
    }
}
void xr_tick_experimental(){
#ifdef P5R_FRAME_FG_DEVELOPMENT
    if(fgInputCaptureArm.exchange(false)){fg_prepare_input_capture();log("FG_INPUT_CAPTURE armed=%u",unsigned(fgInputCapture->request(3)));}
    if(fgInputCapture)fgInputCapture->poll(immediate);
#endif

#ifdef P5R_FRAME_FG_DEVELOPMENT

    const auto requested=setting(L"FrameGenerationProof");
    if(!requested.empty()&&(requested==L"1")!=fgFeatureRequested){
        fg_leave_mode();fgHistoryActive.store(false);fgNativeObserver.store({});fgEndpointEnabled.store(false);
        fgFeatureRequested=requested==L"1";fgRetryAfter=0;fgRuntimeRecovery.reset();
        log("FG_DEV mode=%s world_quality=HOST_SNAPSHOT_UNCHANGED",fgFeatureRequested?"ON":"OFF");
    }
#endif
    if(!fgFeatureRequested||fgFeatureFault.load()||GetTickCount64()<fgRetryAfter){
        fgRuntimeReason=!fgFeatureRequested?"DISABLED":fgFeatureFault.load()?"HARD_FAULT":"RETRY_BACKOFF";
        fg_leave_mode();xr->request_wait_overlap(false);xr->request_extra_frame(false);xr->request_interpolation_prediction_ahead(0);const auto before=xr->submitted();const bool rendered=xr->tick(nullptr,&xr_render);fg_record_submission(rendered,before);return;
    }
    const bool panel=fallbackImage&&(!displayed||sceneContinuity.needs_panel(GetTickCount64(),lastVerifiedScene));
    const auto admission=fg_scene_admission(panel,monoscopicRendering,alternateEyeRendering);
    if(!admission.eligible()){
        fgRuntimeReason="SOURCE_REJECTED";

        const bool previousSuspension=fgSourceSuspended;
        const auto source=fg_scene_view(panel);const bool regular=source.graph&&!pendingRecenter&&!monoscopicRendering&&!alternateEyeRendering;
        fgSourceSuspended=regular&&fgRender&&fgSourceContinuity.suspend(GetTickCount64(),source.camera.source,xr->resolution().generation,fgObservedPeriod,fgRender->status().multiplier);
        fgFrameReady=false;fgUsingRealFallback=false;fgHadCompletePair=false;
        if(!fgSourceSuspended)fg_leave_mode();
        else if(!previousSuspension){
            if(reconstruction)reconstruction->invalidate_history();
            if(fsrReconstruction)fsrReconstruction->invalidate_history();
            log("FG_SOURCE transient_gap=ORDINARY_STEREO history=PRESERVED native_cap=PRESERVED");
        }
        xr->request_wait_overlap(false);xr->request_extra_frame(false);xr->request_interpolation_prediction_ahead(0);
        const auto before=xr->submitted();const bool rendered=xr->tick(nullptr,&xr_render);fg_record_submission(rendered,before);return;
    }

    bool waitOverlap=fgRender&&fgRender->status().multiplier>=3&&
        admission.eligible()&&
        !monoscopicRendering&&!alternateEyeRendering;
#ifdef P5R_FRAME_FG_DEVELOPMENT
    const auto waitOverride=setting(L"FrameGenerationProofWaitOverlap");
    if(!waitOverride.empty())waitOverlap=waitOverride==L"1";
#endif
    xr->request_wait_overlap(waitOverlap);

    for(uint32_t tick=0;tick<(fgRender?fgRender->status().multiplier:2u)+1u;++tick){
        const auto multiplier=fgRender?fgRender->status().multiplier:2u;
        bool extraFrame=GetTickCount64()>=fgRetryAfter&&fg_scene_admission(panel,monoscopicRendering,alternateEyeRendering).eligible();
#ifdef P5R_FRAME_FG_DEVELOPMENT
        extraFrame=extraFrame&&setting(L"FrameGenerationProofExtraFrame")!=L"0";
#endif
        xr->request_extra_frame(extraFrame);

        uint32_t cullingPeriods=std::max(2u,multiplier);
        if(fgRender&&fgObservedPeriod>0&&fgRender->status().sourceInterval>0){
            const auto status=fgRender->status();
            const auto sourcePeriods=std::ceil(static_cast<long double>(std::max(status.sourceInterval,status.deliveryInterval))/fgObservedPeriod);
            if(sourcePeriods<=UINT32_MAX-multiplier)cullingPeriods=std::max(cullingPeriods,uint32_t(sourcePeriods)+multiplier);
        }
        xr->request_interpolation_culling_ahead(cullingPeriods);
        xr->request_interpolation_prediction_ahead(multiplier>1?multiplier-1:0);
        const auto before=xr->submitted();
        const bool rendered=xr->tick_with_pose(nullptr,&xr_render_fg);
        fg_record_submission(rendered,before);
        if(!rendered||!fgFrameReady||fgFeatureFault.load()){if(!fgSourceSuspended||!rendered||fgFeatureFault.load())fg_restore_limit();break;}
        const auto status=fgRender->status();

        if(fgUsingRealFallback||!FrameGenerationSchedule::has_more_display_phases(status.work,status.phase))break;
    }
}
