#include "src/game/gfd_camera.h"
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>
#include <stdexcept>
#include <algorithm>
namespace p5rvr::gfd {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
bool finite(const Rows& m){return std::all_of(m.begin(),m.end(),[](float v){return std::isfinite(v);});}
bool rigid(const Rows& m){
    if(!finite(m)||std::abs(m[12])>1e-4||std::abs(m[13])>1e-4||std::abs(m[14])>1e-4||std::abs(m[15]-1)>1e-4)return false;
    for(unsigned a=0;a<3;++a)for(unsigned b=0;b<3;++b){double dot{};for(unsigned c=0;c<3;++c)dot+=double(m[a*4+c])*m[b*4+c];if(std::abs(dot-(a==b?1.:0.))>.002)return false;}
    const auto determinant=double(m[0])*(double(m[5])*m[10]-double(m[6])*m[9])-double(m[1])*(double(m[4])*m[10]-double(m[6])*m[8])+double(m[2])*(double(m[4])*m[9]-double(m[5])*m[8]);
    return determinant>.998&&determinant<1.002;
}
bool layout_supported(Layout l){return l.slot<14&&l.bytes>=144&&l.viewProjection==0&&l.view==64&&l.eye==128&&(l.previous==UINT32_MAX||(l.previous==144&&l.bytes>=208));}
void layout_valid(Layout l){require(layout_supported(l),"unsupported GFD camera layout");}
size_t base(Layout l,std::span<const unsigned char> data,uint32_t first){layout_valid(l);const auto offset=size_t(first)*16;require(offset<=data.size()&&l.bytes<=data.size()-offset,"camera constant range");return offset;}
Rows read(std::span<const unsigned char> b,size_t offset){Rows out{};memcpy(out.data(),b.data()+offset,64);require(finite(out),"nonfinite camera matrix");return out;}
bool projection_valid(const Rows& p){
    if(!finite(p)||p[0]<=0||p[5]<=0||p[10]>=0||p[11]>=0||std::abs(p[14]+1)>.002)return false;
    for(auto i:{1,3,4,7,8,9,12,13,15})if(std::abs(p[i])>.02)return false;
    return true;
}
}
Rows identity(){Rows r{};r[0]=r[5]=r[10]=r[15]=1;return r;}
Rows multiply(const Rows& a,const Rows& b){Rows out{};for(size_t r=0;r<4;++r)for(size_t c=0;c<4;++c){double value{};for(size_t k=0;k<4;++k)value+=double(a[r*4+k])*b[k*4+c];out[r*4+c]=float(value);}return out;}
namespace {
const char* invert_checked(const Rows& m,Rows& result) noexcept{
    if(!finite(m))return "nonfinite matrix inverse";
    double a[4][8]{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c){a[r][c]=m[r*4+c];a[r][c+4]=r==c?1.:0.;}
    for(unsigned c=0;c<4;++c){unsigned pivot=c;for(unsigned r=c+1;r<4;++r)if(std::abs(a[r][c])>std::abs(a[pivot][c]))pivot=r;if(!(std::abs(a[pivot][c])>1e-10))return "singular camera matrix";if(pivot!=c)for(unsigned k=0;k<8;++k)std::swap(a[pivot][k],a[c][k]);const auto scale=a[c][c];for(auto& v:a[c])v/=scale;for(unsigned r=0;r<4;++r)if(r!=c){const auto factor=a[r][c];for(unsigned k=0;k<8;++k)a[r][k]-=factor*a[c][k];}}
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)result[r*4+c]=float(a[r][c+4]);return finite(result)?nullptr:"inverse overflow";
}
const char* decode_checked(Layout l,std::span<const unsigned char> b,uint32_t first,Source& output) noexcept{
    if(!layout_supported(l))return "unsupported GFD camera layout";
    const auto start=size_t(first)*16;if(start>b.size()||l.bytes>b.size()-start)return "camera constant range";
    Source candidate{};Rows viewProjection{},world{};
    memcpy(candidate.view.data(),b.data()+start+l.view,64);
    if(!finite(candidate.view))return "nonfinite camera matrix";
    if(!rigid(candidate.view))return "GFD view is not rigid affine";
    memcpy(viewProjection.data(),b.data()+start+l.viewProjection,64);
    if(!finite(viewProjection))return "nonfinite camera matrix";
    if(const auto why=invert_checked(candidate.view,world))return why;
    candidate.projection=multiply(viewProjection,world);
    if(!projection_valid(candidate.projection))return "unsupported GFD projection convention";
    candidate.previousKnown=l.previous!=UINT32_MAX;
    if(candidate.previousKnown){memcpy(candidate.previous.data(),b.data()+start+l.previous,64);if(!finite(candidate.previous))return "nonfinite camera matrix";}
    output=candidate;return nullptr;
}
}
Rows inverse(const Rows& m){Rows result{};const auto why=invert_checked(m,result);require(!why,why);return result;}

Matrix columns(const Rows& rows){Matrix result{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)result[c*4+r]=rows[r*4+c];return result;}
Layout reflect(std::span<const unsigned char> code){
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> shader;require(SUCCEEDED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&shader))),"GFD shader reflection");D3D11_SHADER_INPUT_BIND_DESC binding{};
    require(SUCCEEDED(shader->GetResourceBindingDescByName("GFD_VSCONST_VIEWPROJ",&binding))&&binding.Type==D3D_SIT_CBUFFER&&binding.BindCount==1,"missing GFD camera binding");
    auto cb=shader->GetConstantBufferByName("GFD_VSCONST_VIEWPROJ");D3D11_SHADER_BUFFER_DESC desc{};require(SUCCEEDED(cb->GetDesc(&desc)),"GFD camera descriptor");Layout l{};l.slot=binding.BindPoint;l.bytes=desc.Size;
    auto variable=[&](const char* name,uint32_t bytes,bool matrix){auto v=cb->GetVariableByName(name);D3D11_SHADER_VARIABLE_DESC d{};D3D11_SHADER_TYPE_DESC t{};require(SUCCEEDED(v->GetDesc(&d))&&SUCCEEDED(v->GetType()->GetDesc(&t))&&d.Size==bytes&&t.Type==D3D_SVT_FLOAT&&!t.Elements,"GFD camera variable");require(matrix?(t.Class==D3D_SVC_MATRIX_COLUMNS&&t.Rows==4&&t.Columns==4):(t.Class==D3D_SVC_VECTOR&&t.Columns==3),"GFD camera storage convention");return d.StartOffset;};
    l.viewProjection=variable("mtxViewProj",64,true);l.view=variable("mtxView",64,true);l.eye=variable("eyePosition",12,false);D3D11_SHADER_VARIABLE_DESC prior{};if(SUCCEEDED(cb->GetVariableByName("mtxPrevViewProj")->GetDesc(&prior)))l.previous=variable("mtxPrevViewProj",64,true);layout_valid(l);return l;
}
Source decode(Layout l,std::span<const unsigned char> b,uint32_t first){Source result{};const auto why=decode_checked(l,b,first,result);require(!why,why);return result;}
bool try_decode(Layout l,std::span<const unsigned char> b,Source& result,uint32_t first) noexcept{return !decode_checked(l,b,first,result);}
bool affine_projection(Layout l,std::span<const unsigned char> bytes,uint32_t first)noexcept{
    const auto start=size_t(first)*16;if(!layout_supported(l)||start>bytes.size()||l.bytes>bytes.size()-start)return false;
    Rows m{},inverted{};memcpy(m.data(),bytes.data()+start+l.viewProjection,64);
    if(!finite(m)||m[15]<=1e-8f)return false;const auto tolerance=std::abs(m[15])*1e-6f;
    if(std::abs(m[12])>tolerance||std::abs(m[13])>tolerance||std::abs(m[14])>tolerance)return false;
    return !invert_checked(m,inverted);
}

Rows with_fov(const Rows& p,Fov fov){require(projection_valid(p),"unsupported source projection");const auto projected=p5rvr::projection(fov,1,2,DepthRange::D3D);auto out=p;out[0]=projected[0];out[2]=projected[8];out[5]=projected[5];out[6]=projected[9];return out;}
Rows with_pixel_jitter(const Rows& p,Extent size,float x,float y){require(projection_valid(p)&&size.width&&size.height&&std::isfinite(x)&&std::isfinite(y)&&std::abs(x)<=1&&std::abs(y)<=1,"invalid projection pixel jitter");auto result=p;result[2]+=2*x/size.width;result[6]-=2*y/size.height;return result;}
Patch patch(Layout l,std::span<const unsigned char> b,uint32_t first,const Rows& delta,History history,const Rows* previous,const Fov* fov,const PixelJitter* jitter){
    const auto start=base(l,b,first);const auto source=decode(l,b,first);require(rigid(delta),"view delta must be rigid in explicit game units");
    require(history==History::ResetFrozenDraw||(history==History::PreviousEye&&previous&&finite(*previous)),"explicit eye history required");
    Patch out;out.bytes.assign(b.begin(),b.end());out.view=multiply(delta,source.view);auto projected=fov?with_fov(source.projection,*fov):source.projection;if(jitter)projected=with_pixel_jitter(projected,jitter->extent,jitter->x,jitter->y);out.viewProjection=multiply(projected,out.view);
    const auto prior=history==History::ResetFrozenDraw?out.viewProjection:*previous;const auto world=inverse(out.view);const float eye[3]={world[3],world[7],world[11]};
    memcpy(out.bytes.data()+start+l.viewProjection,out.viewProjection.data(),64);memcpy(out.bytes.data()+start+l.view,out.view.data(),64);memcpy(out.bytes.data()+start+l.eye,eye,12);if(l.previous!=UINT32_MAX)memcpy(out.bytes.data()+start+l.previous,prior.data(),64);return out;
}
}
