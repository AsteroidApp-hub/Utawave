// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipEditor.h"

// X キー (クロスフェード) と F キー (フェード)。どのクリップの間 / 端に掛けるかを集めてから、まとめて掛ける
namespace FadeCommands
{
    enum class Mode { FadesOnly, CrossfadeOnly };   // F キー / X キー
    void apply(EditSession&, Mode, bool atZeroCrossing);
    bool rangeHasJoint(const EditSession&);         // 範囲の中に、クロスフェードにできるつなぎ目があるか
}
