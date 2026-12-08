#pragma once
#include "src/input/controller_input.h"
#include <memory>
namespace p5rvr {
bool install_game_input(const controllers::Settings&);
void log_game_input_status();

void apply_game_input_settings(const controllers::Settings&,std::unique_ptr<controllers::Arbiter>);
}
