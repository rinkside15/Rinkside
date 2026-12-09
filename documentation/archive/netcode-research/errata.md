# Errata for the research notes

Corrections found after a note or digest was written. A later verified note overrides an earlier digest; this file records corrections that no newer note covers.

1. **digest-3.txt, claim P7 (puck state).** The claim was that the tPuck at `*0x83C1D274` holds the puck's position (+0x10), velocity (+0x20) and carrier (+0x2B4). That is wrong.
   - The tPuck object is 0x110 bytes. Its +0x20 is a pointer to its 0xE0-byte CPuckTrajectory body.
   - The position, velocity and carrier fields live in the state block at tPuck+0xB0, at block offsets +0x10, +0x20 and +0x2B4.
   - The physics puck reaches that block through a blackboard lookup (`sub_8336B7C0`, then `sub_83438688`).
   - The tPuck constructor writes the object index into the same block (+0x2B8).

   Found by the probe-build track while choosing pointer-free digest ranges (src/online/probe_digest.cpp). Static reading only.
