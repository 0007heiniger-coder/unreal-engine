# Headless Linux Vulkan GPU Container for Unreal Engine 5.9 AgentEditor
#
# Expects a trimmed Linux AgentEditor engine tree (built with build_linux_agent_editor.sh
# using call-me-sensei-app/compiler-toolchain Clang 24 + ld.lld) mounted read-only at /engine,
# a per-session project overlay at /project, and an optional shared Zen DDC cache at /ddc.
#
# Example:
#   docker build -t ue59-agent-editor Engine/Extras/AgentTools/AgentEditorServer
#   docker run --rm --gpus all \
#     -v /srv/ue59-agent-engine:/engine:ro \
#     -v /srv/sessions/user1/MyProject:/project:rw \
#     -v /srv/shared-ddc:/ddc:rw \
#     -e AGENT_EDITOR_TOKEN="replace-with-strong-secret" \
#     -p 8090:8090 \
#     ue59-agent-editor

FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive \
    NVIDIA_VISIBLE_DEVICES=all \
    NVIDIA_DRIVER_CAPABILITIES=graphics,compute,utility,video \
    UE_AGENT_EDITOR=1 \
    AGENT_EDITOR_BIN=/engine/Engine/Binaries/Linux/AgentEditor \
    AGENT_EDITOR_PROJECT=/project/Project.uproject \
    AGENT_EDITOR_HOST=0.0.0.0 \
    AGENT_EDITOR_PORT=8090 \
    AGENT_EDITOR_RES_X=1280 \
    AGENT_EDITOR_RES_Y=720 \
    AGENT_EDITOR_PRESET=minimal \
    AGENT_EDITOR_LOW_MEM=1 \
    AGENT_EDITOR_EXTRA_ARGS=""

RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        libatomic1 \
        libegl1 \
        libgl1 \
        libglib2.0-0 \
        libicu74 \
        libnss3 \
        libpulse0 \
        libstdc++6 \
        libvulkan1 \
        libx11-6 \
        libxext6 \
        libxi6 \
        libxrandr2 \
        libxss1 \
        mesa-vulkan-drivers \
        python3 \
        vulkan-tools \
        xdg-user-dirs \
    && rm -rf /var/lib/apt/lists/*

# Run as non-root user for multi-tenant isolation.
RUN useradd -m -u 1000 -s /bin/bash ue \
    && mkdir -p /app/web /engine /project /ddc /tmp/agent-editor \
    && chown -R ue:ue /app /ddc /tmp/agent-editor

COPY agent_editor_gateway.py /app/agent_editor_gateway.py
COPY web/index.html /app/web/index.html
RUN chown -R ue:ue /app && chmod +x /app/agent_editor_gateway.py

USER ue
WORKDIR /app

EXPOSE 8090

HEALTHCHECK --interval=10s --timeout=3s --start-period=60s --retries=6 \
    CMD curl -fsS http://127.0.0.1:${AGENT_EDITOR_PORT}/healthz || exit 1

ENTRYPOINT ["python3", "/app/agent_editor_gateway.py"]
