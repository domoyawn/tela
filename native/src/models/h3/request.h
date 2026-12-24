#pragma once

#include "models/h3/dit.h"

#include <filesystem>

namespace tela::engine {
struct Prompt;
}

namespace tela::engine::request {

model::Request read(const std::filesystem::path& file);
void write(const model::Request& request, const std::filesystem::path& file);
void apply_external_conditioning(model::Request& request, const std::filesystem::path& file);
Prompt read_external_prompt(const std::filesystem::path& file);

}
