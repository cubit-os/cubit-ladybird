# The hosted (Linux) build of the CuBit browser window: Ladybird's own CI
# image (Meta/Docker/ci at the pinned commit, built as
# cubit-ladybird-ci:2026.47.8 by the phase 0 build), plus the Ada compiler
# of the same GCC (16), gprbuild and SDL2 for the window. The toolkit's Ada
# and Ladybird's C++ then link with one toolchain.
#
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
FROM cubit-ladybird-ci:2026.47.8
RUN apt-get update -o APT::Update::Error-Mode=any \
    && apt-get install -y --no-install-recommends gnat-16 gprbuild libsdl2-dev imagemagick \
    && for tool in gnat gnatmake gnatbind gnatlink gnatls gnatprep gnatchop gnatkr gnatname gnatclean; do \
         ln -sf "/usr/bin/$tool-16" "/usr/local/bin/$tool"; \
       done \
    && rm -rf /var/lib/apt/lists/*
