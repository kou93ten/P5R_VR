#include "src/host/pass_capture.h"
#include <wrl/client.h>
#include <algorithm>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
template<class View> passes::Surface resource(View* view){
    passes::Surface s{};if(!view)return s;
    s.view=trace_object_id(view);ComPtr<ID3D11Resource> r;view->GetResource(&r);
    s.resource=trace_object_id(r.Get());ComPtr<ID3D11Texture2D> t;
    if(r&&SUCCEEDED(r.As(&t))){D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        s.resourceWidth=d.Width;s.resourceHeight=d.Height;s.resourceFormat=d.Format;s.samples=d.SampleDesc.Count;s.bind=d.BindFlags;
        s.width=d.Width;s.height=d.Height;s.mips=d.MipLevels;s.slices=d.ArraySize;s.shapeKnown=1;}
    return s;
}
void selected(passes::Surface& s,uint32_t mip,uint32_t first,uint32_t slices,uint32_t mips=1){
    if(mips==0xffffffffu&&mip<s.mips)mips=s.mips-mip;
    if(slices==0xffffffffu&&first<s.slices)slices=s.slices-first;
    if(!s.shapeKnown||mip>=s.mips||first>=s.slices||!slices||slices>s.slices-first||!mips||mips>s.mips-mip){s.shapeKnown=0;return;}
    s.mip=mip;s.mips=mips;s.firstSlice=first;s.slices=slices;
    s.width=std::max(1u,s.resourceWidth>>mip);s.height=std::max(1u,s.resourceHeight>>mip);
}
passes::Surface describe(ID3D11RenderTargetView* v){
    auto s=resource(v);if(!v)return s;D3D11_RENDER_TARGET_VIEW_DESC d{};v->GetDesc(&d);s.format=d.Format;s.dimension=d.ViewDimension;
    switch(d.ViewDimension){
    case D3D11_RTV_DIMENSION_TEXTURE2D:selected(s,d.Texture2D.MipSlice,0,1);break;
    case D3D11_RTV_DIMENSION_TEXTURE2DARRAY:selected(s,d.Texture2DArray.MipSlice,d.Texture2DArray.FirstArraySlice,d.Texture2DArray.ArraySize);break;
    case D3D11_RTV_DIMENSION_TEXTURE2DMS:selected(s,0,0,1);break;
    case D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY:selected(s,0,d.Texture2DMSArray.FirstArraySlice,d.Texture2DMSArray.ArraySize);break;
    default:s.shapeKnown=0;break;
    }return s;
}
passes::Surface describe(ID3D11DepthStencilView* v){
    auto s=resource(v);if(!v)return s;D3D11_DEPTH_STENCIL_VIEW_DESC d{};v->GetDesc(&d);s.format=d.Format;s.dimension=d.ViewDimension;s.flags=d.Flags;
    switch(d.ViewDimension){
    case D3D11_DSV_DIMENSION_TEXTURE2D:selected(s,d.Texture2D.MipSlice,0,1);break;
    case D3D11_DSV_DIMENSION_TEXTURE2DARRAY:selected(s,d.Texture2DArray.MipSlice,d.Texture2DArray.FirstArraySlice,d.Texture2DArray.ArraySize);break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMS:selected(s,0,0,1);break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY:selected(s,0,d.Texture2DMSArray.FirstArraySlice,d.Texture2DMSArray.ArraySize);break;
    default:s.shapeKnown=0;break;
    }return s;
}
passes::Surface describe(ID3D11ShaderResourceView* v){
    auto s=resource(v);if(!v)return s;D3D11_SHADER_RESOURCE_VIEW_DESC d{};v->GetDesc(&d);s.format=d.Format;s.dimension=d.ViewDimension;
    switch(d.ViewDimension){
    case D3D11_SRV_DIMENSION_TEXTURE2D:selected(s,d.Texture2D.MostDetailedMip,0,1,d.Texture2D.MipLevels);break;
    case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:selected(s,d.Texture2DArray.MostDetailedMip,d.Texture2DArray.FirstArraySlice,d.Texture2DArray.ArraySize,d.Texture2DArray.MipLevels);break;
    case D3D11_SRV_DIMENSION_TEXTURE2DMS:selected(s,0,0,1);break;
    case D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY:selected(s,0,d.Texture2DMSArray.FirstArraySlice,d.Texture2DMSArray.ArraySize);break;
    case D3D11_SRV_DIMENSION_TEXTURECUBE:selected(s,d.TextureCube.MostDetailedMip,0,6,d.TextureCube.MipLevels);break;
    default:s.shapeKnown=0;break;
    }return s;
}
void surface(FILE* f,const passes::Surface& s){
    if(!s.view){fputs("{\"view\":0}",f);return;}
    fprintf(f,"{\"view\":%llu,\"resource\":%llu,\"width\":%u,\"height\":%u,\"resource_width\":%u,\"resource_height\":%u,\"format\":%u,\"resource_format\":%u,\"samples\":%u,\"bind\":%u,\"mip\":%u,\"mips\":%u,\"first_slice\":%u,\"slices\":%u,\"dimension\":%u,\"flags\":%u,\"shape_known\":%u}",s.view,s.resource,s.width,s.height,s.resourceWidth,s.resourceHeight,s.format,s.resourceFormat,s.samples,s.bind,s.mip,s.mips,s.firstSlice,s.slices,s.dimension,s.flags,s.shapeKnown);
}
}
passes::ResourceRef capture_resource_ref(ID3D11Resource* resource){
    passes::ResourceRef result{};if(!resource)return result;result.resource=trace_object_id(resource);
    D3D11_RESOURCE_DIMENSION type{};resource->GetType(&type);result.dimension=type;
    if(type==D3D11_RESOURCE_DIMENSION_BUFFER){ComPtr<ID3D11Buffer> buffer;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&buffer)))){D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);result.simple=uint32_t(d.ByteWidth>0&&!(d.BindFlags&D3D11_BIND_STREAM_OUTPUT)&&!(d.MiscFlags&(0x60000|D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX|D3D11_RESOURCE_MISC_SHARED_NTHANDLE)));}}
    if(type==D3D11_RESOURCE_DIMENSION_TEXTURE2D){ComPtr<ID3D11Texture2D> texture;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture)))){D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);result.simple=uint32_t(d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&!(d.MiscFlags&(0x60000|D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX|D3D11_RESOURCE_MISC_SHARED_NTHANDLE)));}}
    if(!result.resource)result.simple=0;return result;
}
passes::ResourceRef capture_srv_ref(ID3D11ShaderResourceView* view){
    if(!view)return {};ComPtr<ID3D11Resource> resource;view->GetResource(&resource);auto result=capture_resource_ref(resource.Get());D3D11_SHADER_RESOURCE_VIEW_DESC d{};view->GetDesc(&d);
    if(result.dimension==D3D11_RESOURCE_DIMENSION_BUFFER){if(d.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER&&d.ViewDimension!=D3D11_SRV_DIMENSION_BUFFEREX)result.simple=0;}
    else if(result.dimension==D3D11_RESOURCE_DIMENSION_TEXTURE2D){if(d.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||d.Texture2D.MostDetailedMip!=0||(d.Texture2D.MipLevels!=1&&d.Texture2D.MipLevels!=UINT(-1)))result.simple=0;}
    return result;
}
void write_ref_json(FILE* f,const passes::ResourceRef& ref){if(!ref.resource){fputc('0',f);return;}fprintf(f,"{\"resource\":%llu,\"dimension\":%u,\"simple\":%u}",ref.resource,ref.dimension,ref.simple);}
void write_refs_json(FILE* f,const passes::ResourceRef* refs,size_t count){

    std::array<char,16384> text{};size_t used=0;text[used++]='[';
    for(size_t i=0;i<count;++i){if(i)text[used++]=',';
        if(!refs[i].resource)text[used++]='0';
        else {const int n=snprintf(text.data()+used,text.size()-used,"{\"resource\":%llu,\"dimension\":%u,\"simple\":%u}",refs[i].resource,refs[i].dimension,refs[i].simple);
            if(n<0||size_t(n)>=text.size()-used){fputs("null",f);return;}used+=size_t(n);}
    }text[used++]=']';fwrite(text.data(),1,used,f);
}
void write_hash_json(FILE* f,const std::array<unsigned char,32>& value){
    std::array<char,64> text{};constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<value.size();++i){text[i*2]=digits[value[i]>>4];text[i*2+1]=digits[value[i]&15];}fwrite(text.data(),1,text.size(),f);
}
void write_shader_json(FILE* f,const char* name,const ShaderFacts& facts){
    fprintf(f,",\"%s_hash\":\"",name);if(facts.magic&&std::any_of(facts.hash.begin(),facts.hash.end(),[](auto b){return b!=0;}))write_hash_json(f,facts.hash);
    fprintf(f,"\",\"%s_runtime_entry\":%u,\"%s_conflict\":%u",name,facts.runtimeEntry,name,facts.conflict);
}
passes::Snapshot capture_pass_state(ID3D11DeviceContext* ctx){
    passes::Snapshot s{};
    ID3D11RenderTargetView* colors[8]{};ID3D11DepthStencilView* depth{};
    ctx->OMGetRenderTargets(8,colors,&depth);
    for(size_t i=0;i<8;++i){s.colors[i]=describe(colors[i]);if(colors[i])colors[i]->Release();}
    s.depth=describe(depth);if(depth)depth->Release();
    ID3D11UnorderedAccessView* uavs[64]{};ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
    const UINT uavCount=device&&device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64u:8u;
    ctx->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,uavCount,uavs);
    for(size_t i=0;i<uavCount;++i)if(uavs[i]){s.graphicsUavs|=uint64_t(1)<<i;uavs[i]->Release();}
    ID3D11ShaderResourceView* inputs[16]{};ctx->PSGetShaderResources(0,16,inputs);
    for(size_t i=0;i<16;++i){s.inputs[i]=describe(inputs[i]);if(inputs[i])inputs[i]->Release();}
    ID3D11ShaderResourceView* vertexInputs[128]{},*pixelInputs[128]{};ctx->VSGetShaderResources(0,128,vertexInputs);ctx->PSGetShaderResources(0,128,pixelInputs);
    for(size_t i=0;i<128;++i){s.vertexInputs[i]=capture_srv_ref(vertexInputs[i]);s.pixelInputs[i]=capture_srv_ref(pixelInputs[i]);if(vertexInputs[i])vertexInputs[i]->Release();if(pixelInputs[i])pixelInputs[i]->Release();}
    ID3D11Buffer* vb[32]{},*vcb[14]{},*pcb[14]{};ctx->IAGetVertexBuffers(0,32,vb,s.vertexStrides.data(),s.vertexOffsets.data());ctx->VSGetConstantBuffers(0,14,vcb);ctx->PSGetConstantBuffers(0,14,pcb);
    for(size_t i=0;i<32;++i){s.vertexBuffers[i]=capture_resource_ref(vb[i]);if(vb[i])vb[i]->Release();}
    for(size_t i=0;i<14;++i){s.vertexConstants[i]=capture_resource_ref(vcb[i]);s.pixelConstants[i]=capture_resource_ref(pcb[i]);if(vcb[i])vcb[i]->Release();if(pcb[i])pcb[i]->Release();}
    ComPtr<ID3D11Buffer> ib;DXGI_FORMAT indexFormat{};ctx->IAGetIndexBuffer(&ib,&indexFormat,&s.indexOffset);s.indexFormat=indexFormat;s.indexBuffer=capture_resource_ref(ib.Get());
    ComPtr<ID3D11InputLayout> layout;ctx->IAGetInputLayout(&layout);s.inputLayout=trace_object_id(layout.Get());s.layoutCode=layout_facts(layout.Get());
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ctx->VSGetShader(&vs,nullptr,&s.vertexClasses);ctx->PSGetShader(&ps,nullptr,&s.pixelClasses);
    s.vertexShader=trace_object_id(vs.Get());s.pixelShader=trace_object_id(ps.Get());
    s.vertexCode=shader_facts(vs.Get());s.pixelCode=shader_facts(ps.Get());
    ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> dsShader;
    ctx->GSGetShader(&gs,nullptr,nullptr);ctx->HSGetShader(&hs,nullptr,nullptr);ctx->DSGetShader(&dsShader,nullptr,nullptr);
    s.otherGraphicsStages=(gs?1u:0u)|(hs?2u:0u)|(dsShader?4u:0u);
    D3D11_VIEWPORT vp[16]{};s.viewportCount=16;ctx->RSGetViewports(&s.viewportCount,vp);s.viewportCount=std::min(16u,s.viewportCount);
    for(size_t i=0;i<s.viewportCount;++i)s.viewports[i]={vp[i].TopLeftX,vp[i].TopLeftY,vp[i].Width,vp[i].Height,vp[i].MinDepth,vp[i].MaxDepth};
    D3D11_RECT rect[16]{};s.scissorCount=16;ctx->RSGetScissorRects(&s.scissorCount,rect);s.scissorCount=std::min(16u,s.scissorCount);
    for(size_t i=0;i<s.scissorCount;++i)s.scissors[i]={rect[i].left,rect[i].top,rect[i].right,rect[i].bottom};
    D3D11_PRIMITIVE_TOPOLOGY topology{};ctx->IAGetPrimitiveTopology(&topology);s.topology=topology;
    ComPtr<ID3D11BlendState> blend;ctx->OMGetBlendState(&blend,s.blendFactor.data(),&s.sampleMask);s.blendState=trace_object_id(blend.Get());
    D3D11_BLEND_DESC bd{};
    if(blend)blend->GetDesc(&bd);else for(auto& b:bd.RenderTarget){b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;}
    s.alphaToCoverage=bd.AlphaToCoverageEnable;s.independentBlend=bd.IndependentBlendEnable;
    for(size_t i=0;i<8;++i){const auto& b=bd.RenderTarget[i];s.blend[i]={uint32_t(b.BlendEnable),uint32_t(b.SrcBlend),uint32_t(b.DestBlend),uint32_t(b.BlendOp),uint32_t(b.SrcBlendAlpha),uint32_t(b.DestBlendAlpha),uint32_t(b.BlendOpAlpha),b.RenderTargetWriteMask};}
    ComPtr<ID3D11DepthStencilState> ds;ctx->OMGetDepthStencilState(&ds,&s.stencilReference);s.depthState=trace_object_id(ds.Get());
    D3D11_DEPTH_STENCIL_DESC dd{};if(ds)ds->GetDesc(&dd);else{dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS;dd.StencilReadMask=dd.StencilWriteMask=0xff;}
    s.depthEnabled=dd.DepthEnable;s.depthWrite=dd.DepthWriteMask;s.depthFunction=dd.DepthFunc;s.stencilEnabled=dd.StencilEnable;s.stencilReadMask=dd.StencilReadMask;s.stencilWriteMask=dd.StencilWriteMask;
    ComPtr<ID3D11RasterizerState> rs;ctx->RSGetState(&rs);s.rasterState=trace_object_id(rs.Get());
    D3D11_RASTERIZER_DESC rd{};if(rs)rs->GetDesc(&rd);else{rd.CullMode=D3D11_CULL_BACK;rd.FillMode=D3D11_FILL_SOLID;}
    s.scissorEnabled=rd.ScissorEnable;s.cullMode=rd.CullMode;s.fillMode=rd.FillMode;
    return s;
}
void write_pass_json(FILE* f,const passes::Run& r){
    const auto& s=r.state;
    write_shader_json(f,"vs",s.vertexCode);write_shader_json(f,"ps",s.pixelCode);
    auto refs=[&](const char* name,const auto& values){fprintf(f,",\"%s\":",name);write_refs_json(f,values.data(),values.size());};
    refs("vs_inputs",s.vertexInputs);refs("ps_inputs",s.pixelInputs);refs("vertex_buffers",s.vertexBuffers);refs("vs_constants",s.vertexConstants);refs("ps_constants",s.pixelConstants);
    const auto& k=s.resourceKnown;
    fprintf(f,",\"vs_input_known\":[%llu,%llu],\"ps_input_known\":[%llu,%llu],\"vertex_buffer_known\":%u,\"vs_constant_known\":%u,\"ps_constant_known\":%u,\"index_known\":%u,\"layout_known\":%u,\"input_layout\":%llu,\"index_format\":%u,\"index_offset\":%u,\"argument_offset\":%u,\"argument_bytes\":%u,\"argument_valid\":%u",k.vsInputs[0],k.vsInputs[1],k.psInputs[0],k.psInputs[1],k.vertexBuffers,k.vsConstants,k.psConstants,k.indexBuffer,k.inputLayout,s.inputLayout,s.indexFormat,s.indexOffset,s.argumentOffset,s.argumentBytes,s.argumentValid);
    fprintf(f,",\"layout_vertex_slots\":%u,\"layout_complete\":%u,\"layout_runtime_entry\":%u,\"layout_shader_hash\":\"",s.layoutCode.vertexSlots,s.layoutCode.complete,s.layoutCode.runtimeEntry);
    if(s.layoutCode.complete)write_hash_json(f,s.layoutCode.shaderHash);fputc('"',f);
    fputs(",\"layout_signature_hash\":\"",f);if(s.layoutCode.complete)write_hash_json(f,s.layoutCode.signatureHash);fputc('"',f);
    fputs(",\"index_buffer\":",f);write_ref_json(f,s.indexBuffer);fputs(",\"arguments\":",f);write_ref_json(f,s.arguments);
    fputs(",\"vertex_strides\":[",f);for(size_t i=0;i<32;++i)fprintf(f,"%s%u",i?",":"",s.vertexStrides[i]);fputs("],\"vertex_offsets\":[",f);for(size_t i=0;i<32;++i)fprintf(f,"%s%u",i?",":"",s.vertexOffsets[i]);fputc(']',f);
    fprintf(f,",\"vs_classes\":%u,\"ps_classes\":%u,\"other_graphics_stages\":%u,\"graphics_uavs\":%llu",s.vertexClasses,s.pixelClasses,s.otherGraphicsStages,s.graphicsUavs);
    fprintf(f,",\"record\":%llu,\"core_draw_seq\":%llu,\"first_ordinal\":%llu,\"last_ordinal\":%llu,\"draw_count\":%llu,\"first_qpc\":%llu,\"last_qpc\":%llu,\"caller\":%llu,\"draw_kind\":%u,\"deferred\":%u,\"minimum_elements\":%u,\"maximum_elements\":%u,\"arguments_known\":%u,\"known_mask\":%u,\"input_known_mask\":%u,\"ps_input_coverage\":16,\"vs\":%llu,\"ps\":%llu,\"topology\":%u,\"colors\":[",r.record,r.coreDraw,r.firstOrdinal,r.lastOrdinal,r.draws,r.firstQpc,r.lastQpc,r.caller,r.kind,r.deferred,r.minimumElements,r.maximumElements,r.argumentsKnown,s.known,s.inputKnown,s.vertexShader,s.pixelShader,s.topology);
    for(size_t i=0;i<8;++i){if(i)fputc(',',f);surface(f,s.colors[i]);}fputs("],\"depth\":",f);surface(f,s.depth);
    fputs(",\"camera_bindings\":[",f);bool comma=false;
    for(size_t i=0;i<14;++i)if(r.bindings.versions[i]){fprintf(f,"%s{\"slot\":%zu,\"version\":%llu,\"first_constant\":%u,\"constant_count\":%u}",comma?",":"",i,r.bindings.versions[i],r.bindings.first[i],r.bindings.count[i]);comma=true;}
    fputc(']',f);
    fputs(",\"inputs\":[",f);for(size_t i=0;i<16;++i){if(i)fputc(',',f);surface(f,s.inputs[i]);}
    fputs("],\"viewports\":[",f);for(size_t i=0;i<s.viewportCount;++i){auto& v=s.viewports[i];fprintf(f,"%s[%.9g,%.9g,%.9g,%.9g,%.9g,%.9g]",i?",":"",v.x,v.y,v.width,v.height,v.minimum,v.maximum);}
    fputs("],\"scissors\":[",f);for(size_t i=0;i<s.scissorCount;++i){auto& v=s.scissors[i];fprintf(f,"%s[%d,%d,%d,%d]",i?",":"",v.left,v.top,v.right,v.bottom);}
    fprintf(f,"],\"blend_state\":%llu,\"sample_mask\":%u,\"alpha_to_coverage\":%u,\"independent_blend\":%u,\"blend_factor\":[%.9g,%.9g,%.9g,%.9g],\"blend\":[",s.blendState,s.sampleMask,s.alphaToCoverage,s.independentBlend,s.blendFactor[0],s.blendFactor[1],s.blendFactor[2],s.blendFactor[3]);
    for(size_t i=0;i<8;++i){const auto& b=s.blend[i];fprintf(f,"%s{\"enabled\":%u,\"source\":%u,\"destination\":%u,\"operation\":%u,\"source_alpha\":%u,\"destination_alpha\":%u,\"operation_alpha\":%u,\"write_mask\":%u}",i?",":"",b.enabled,b.source,b.destination,b.operation,b.sourceAlpha,b.destinationAlpha,b.operationAlpha,b.writeMask);}
    fprintf(f,"],\"depth_state\":%llu,\"depth_enabled\":%u,\"depth_write\":%u,\"depth_function\":%u,\"stencil_enabled\":%u,\"stencil_reference\":%u,\"stencil_read_mask\":%u,\"stencil_write_mask\":%u,\"raster_state\":%llu,\"scissor_enabled\":%u,\"cull_mode\":%u,\"fill_mode\":%u",s.depthState,s.depthEnabled,s.depthWrite,s.depthFunction,s.stencilEnabled,s.stencilReference,s.stencilReadMask,s.stencilWriteMask,s.rasterState,s.scissorEnabled,s.cullMode,s.fillMode);
}
}
