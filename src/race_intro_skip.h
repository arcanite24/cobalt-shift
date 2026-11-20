// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// Skipping the pre-race intro (the camera shots of the player's car before
// the countdown): see race_intro_skip.cpp.

#pragma once

namespace rex::input {
class InputSystem;
}

namespace cobalt::race_intro {

// Before any guest thread polls input.
void SetInput(rex::input::InputSystem* input);

// From the race start sequence's update (sub_822E6AD0): whether the intro is
// playing (Start Race taken, not loading, before GO) and its clock.
void OnSequence(bool playing, double clock);

// From the main loop's frame time (sub_821F6AF8): true with the frame time
// to use while a skip fast-forwards the intro.
bool FastForward(double& dt);

}  // namespace cobalt::race_intro
