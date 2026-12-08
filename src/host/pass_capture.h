#pragma once
#include "src/renderer/shared/pass_model.h"
#include <d3d11.h>
#include <cstdio>
namespace p5rvr {
uint64_t trace_object_id(ID3D11DeviceChild* object);
passes::Snapshot capture_pass_state(ID3D11DeviceContext* context);
passes::ResourceRef capture_resource_ref(ID3D11Resource*);
passes::ResourceRef capture_srv_ref(ID3D11ShaderResourceView*);
void write_ref_json(FILE*,const passes::ResourceRef&);
void write_refs_json(FILE*,const passes::ResourceRef*,size_t);
void write_hash_json(FILE*,const std::array<unsigned char,32>&);
void write_shader_json(FILE*,const char*,const ShaderFacts&);
void write_pass_json(FILE* file,const passes::Run& run);
}
