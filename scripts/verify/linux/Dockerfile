# Blood DSP — Linux check of file input (drop, open dialog, --file) on a real X server.
# Used by scripts/verify/linux/run.sh; works on x86_64 and arm64 hosts.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      clang lld pkg-config curl ca-certificates git python3 \
      libx11-dev libxext-dev libcairo2-dev libpango1.0-dev \
      xvfb xauth xdotool xclip x11-utils openbox zenity \
    && rm -rf /var/lib/apt/lists/*
ARG BLOOD_VERSION=0.0.26
RUN set -eu; \
    case "$(uname -m)" in \
      x86_64) arch=x86_64 ;; \
      aarch64|arm64) arch=arm64 ;; \
      *) echo "unsupported architecture $(uname -m)" >&2; exit 1 ;; \
    esac; \
    curl -fsSL "https://github.com/anomalyco/blood/releases/download/v${BLOOD_VERSION}/blood-${BLOOD_VERSION}-linux-${arch}.tar.gz" -o /tmp/blood.tar.gz; \
    tar -xzf /tmp/blood.tar.gz -C /usr/local/bin; \
    rm /tmp/blood.tar.gz; \
    blood --version
ENV BLOOD_CC=clang
WORKDIR /work
