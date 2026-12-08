#pragma once
#include "src/renderer/shared/draw_snapshot.h"
#include "src/openxr/tracked_camera.h"
#include <optional>
namespace p5rvr {

inline gfd::Rows hud_projection(const Pose& eye,const Pose& head,Fov fov,float aspect=16.f/9,float horizontalRadians=1.22173048f,float distance=2){
    if(!std::isfinite(aspect)||aspect<=0||!std::isfinite(horizontalRadians)||horizontalRadians<=0||horizontalRadians>=3||!std::isfinite(distance)||distance<=0)throw std::invalid_argument("HUD canvas dimensions");
    auto panel=gfd::identity();panel[0]=distance*std::tan(horizontalRadians/2);panel[5]=panel[0]/aspect;panel[11]=-distance;
    const auto p=projection(fov,.01f,1000,DepthRange::D3D);gfd::Rows rows{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)rows[r*4+c]=p[c*4+r];
    return gfd::multiply(rows,gfd::multiply(tracked_view_delta(eye,head,1),panel));
}
class UiProjection {
public:
    explicit UiProjection(ID3D11Device*,ID3D11Resource* finalTarget=nullptr,bool cacheStates=true,bool stableDepth=true);~UiProjection();
    void track(ID3D11DeviceContext* source,std::span<const unsigned char> vertexCode,DrawSnapshot&,ID3D11VertexShader* verifiedBoundShader=nullptr,bool canvasOperation=false,bool forceProjection=false,std::span<const unsigned char> pixelCode={},ID3D11Resource* canvas=nullptr);
    struct ClipProjection {UINT slot{},offset{};};
    std::optional<ClipProjection> clip_projection(const DrawSnapshot&)const;
    void project_to_canvas(DrawSnapshot&,ID3D11Resource* canvas);
    void project_affine_camera(DrawSnapshot&);

    bool canvas_shader(const DrawSnapshot&)const;
    bool authored_canvas_shader(const DrawSnapshot&)const;

    bool project_screen_image(DrawSnapshot&,UINT sourceSlot);

    std::optional<UINT> screen_image_source(const DrawSnapshot&)const;
    std::optional<UINT> canvas_copy_source(const DrawSnapshot&)const;
    bool simple_camera_sprite(const DrawSnapshot&,bool allowMrt=false)const;
    bool matrix_only_camera(const DrawSnapshot&)const;
    bool video_content(const DrawSnapshot&)const;
    bool has_content(ID3D11Resource*)const;
    void prepare_canvas_operations(ID3D11Resource*);
    using TextureAllocator=Microsoft::WRL::ComPtr<ID3D11Resource>(*)(void*,const D3D11_TEXTURE2D_DESC&,uint64_t&,uint64_t);
    UINT select(ID3D11Resource* finalColor,uint64_t budgetBytes,Extent presentation={},TextureAllocator=nullptr,void* allocatorState=nullptr,UINT samples=1);
    uint64_t bytes()const;
    struct Stats {uint64_t rasterCreates{},depthCreates{},clipCreates{},depthViewCreates{},immutableHits{},depthViewHits{};};
    Stats stats()const;
    void mirror_clear(ID3D11DeviceContext*,ID3D11Resource* originalDepth,UINT flags,float depth,UINT8 stencil,ID3D11Resource* uiTarget);
    ID3D11Resource* mirrored_depth(ID3D11Resource* originalDepth)const;
    void battle_hud_head(const gfd::Rows&,Fov);
    void update(ID3D11DeviceContext*,const gfd::Rows* projection,const gfd::Rows* eyeDelta=nullptr,const Fov* eyeFov=nullptr);
private:struct State;std::unique_ptr<State> state_;
};
}
