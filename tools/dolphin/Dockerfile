# Build environment for Dolphin's Android app (tools/dolphin/build.sh): the
# SDK, NDK and CMake that Dolphin's Source/Android/app/build.gradle.kts names.
# Used by compose.yaml's dolphin service.
FROM --platform=linux/amd64 ubuntu:24.04

ARG DEBIAN_FRONTEND=noninteractive
SHELL ["/bin/bash", "-o", "pipefail", "-c"]
ENV PYTHONDONTWRITEBYTECODE=1

# No cmake or ninja from apt: Gradle takes CMake (with its ninja) from the SDK
# below, at the version build.sh names in local.properties.
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates \
      curl \
      file \
      git \
      openjdk-21-jdk-headless \
      python3 \
      unzip \
      xz-utils \
      zip \
    && rm -rf /var/lib/apt/lists/*

# Google's command-line tools, pinned by version and checksum (from
# dl.google.com/android/repository/repository2-3.xml).
ENV ANDROID_HOME=/opt/android-sdk
ARG CMDLINE_TOOLS=commandlinetools-linux-16111833_latest.zip
ARG CMDLINE_TOOLS_SHA1=e025545c62a8e64c7559119566a569fb1dec5f60
RUN curl -fsSLo /tmp/tools.zip "https://dl.google.com/android/repository/$CMDLINE_TOOLS" \
    && echo "$CMDLINE_TOOLS_SHA1  /tmp/tools.zip" | sha1sum -c - \
    && mkdir -p "$ANDROID_HOME/cmdline-tools" \
    && unzip -q /tmp/tools.zip -d "$ANDROID_HOME/cmdline-tools" \
    && mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest" \
    && rm /tmp/tools.zip
ENV PATH=$ANDROID_HOME/cmdline-tools/latest/bin:$PATH

# Dolphin's compileSdk (37), the build tools its Android Gradle plugin uses,
# platform tools, its NDK (ndkVersion) and a CMake in its range (3.25 to
# 4.2.1). Gradle would download them otherwise, on every run. Installing them
# accepts Google's Android SDK License Agreement. sdkmanager now runs Google's
# Android CLI, which sends usage metrics unless told not to, so the CLI is
# called directly, with --no-metrics.
ARG NDK_VERSION=30.0.15729638
ARG CMAKE_VERSION=4.1.2
ARG BUILD_TOOLS=37.0.0
RUN android --no-metrics --sdk="$ANDROID_HOME" sdk install "platforms/android-37.0" "build-tools/$BUILD_TOOLS" \
         "platform-tools" "ndk/$NDK_VERSION" "cmake/$CMAKE_VERSION" < /dev/null > /dev/null \
    && test ! -e /root/.android/cli/analytics \
    && test -f "$ANDROID_HOME/ndk/$NDK_VERSION/build/cmake/android.toolchain.cmake" \
    && test -x "$ANDROID_HOME/cmake/$CMAKE_VERSION/bin/cmake"
ENV ANDROID_NDK=$ANDROID_HOME/ndk/$NDK_VERSION
ENV ANDROID_CMAKE=$ANDROID_HOME/cmake/$CMAKE_VERSION
ENV ANDROID_BUILD_TOOLS=$ANDROID_HOME/build-tools/$BUILD_TOOLS

# The checkout is bind-mounted from the host, where its files can have another
# owner; without this git refuses to work in it.
RUN git config --system --add safe.directory '*'
WORKDIR /workspaces/thimsy-os
