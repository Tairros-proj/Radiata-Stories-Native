#pragma once
#include "combat_targeting.h"
#include "scene.h"

namespace radiata::scene {
// Source398180 + quaternion-to-Euler1ea360. This is the absolute planar
// target-angle observation used by primary2, NOT an approach/contact radius.
// The quaternion is the independent actor anchor's native passive orientation.
float combatAttackFacingAngle(CombatTargetPosition self,CombatTargetPosition target,Vec4 orientation);
}
