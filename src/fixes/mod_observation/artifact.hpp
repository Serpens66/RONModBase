#pragma once

#include "game/ee2024/build.hpp"
#include "hooks/manager.hpp"
#include "mods/replay_artifact.hpp"

namespace rf::mod_observation {

void bind_replay_artifact(mods::WantsReplayArtifact wants, mods::ReplayArtifactFinished finished) noexcept;
std::vector<HookRequest> artifact_hooks(const BuildIdentity& identity, bool replay_only = false);

}
