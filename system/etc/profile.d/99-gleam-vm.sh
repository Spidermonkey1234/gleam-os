# GleamOS 1.2.3 — Adaptive VM & Legacy GPU Graphics Environment
if [ -f /run/gleam-vm ]; then
    export MESA_GLTHREAD=true
    export LP_NUM_THREADS="${LP_NUM_THREADS:-$(nproc 2>/dev/null || echo 4)}"
fi
if [ -f /run/gleam-tesla-gpu ]; then
    # NVIDIA Tesla (nv50, e.g. GeForce 8600M GT / 9500 GT): avoids yellow FBO dock corruption & WebKit freezes!
    export WEBKIT_DISABLE_COMPOSITING_MODE=1
    export LIBGL_ALWAYS_SOFTWARE=1
fi
