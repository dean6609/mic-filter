MicFilter for Linux (x86_64, PipeWire or PulseAudio)

START
Open MicFilter-Linux-x86_64.AppImage with an AppImage manager (such as CachyOS
Package Installer or Gear Lever), or run it from a terminal:

    chmod +x MicFilter-Linux-x86_64.AppImage
    ./MicFilter-Linux-x86_64.AppImage

If you built MicFilter locally with ./build.sh, run ./micfilter instead (and
optionally add a menu entry with ./micfilter --install, removable with
micfilter --uninstall).

  1. Choose your microphone with the arrow keys and press Enter.
  2. MicFilter creates a virtual microphone called "MicFilter-Microphone" and
     makes it the system default, so most apps use it right away. In apps that
     keep their own choice, pick "MicFilter-Microphone".
  3. Keep the window open while you talk. Press q to stop: the virtual
     microphone is removed and your previous default microphone comes back.
     If the window was force-closed instead, open MicFilter again: it removes
     the leftover virtual microphone and brings your previous default back.

KEYS
space  noise reduction on/off      v  voice sound (Natural, Clear, Broadcast, Deep)
s      silence between words       o  original microphone sound (0% or 15%)
m      change microphone           q  quit

REQUIREMENTS
A desktop with PipeWire (pipewire-pulse) or PulseAudio and the "pactl" tool,
which most distributions install by default. If it is missing, MicFilter shows
the command to install it. MicFilter runs on Ubuntu 22.04 or newer, or any
distribution with glibc 2.35 or newer.

Everything runs on your computer. Nothing is recorded or uploaded.
Licenses for MicFilter, RNNoise, the SpeexDSP resampler and miniaudio are
included in this folder.
