# Image for the biorand-re0 generator agent. The build context is the root of the repository,
# with the lib/biohazard-utils submodule checked out.
#
#   docker build .                                                  the image (what the server deploys)
#   docker build --target test .                                    also runs the loader (native and Wine) and .NET tests (CI)
#   docker build --target loader-dll -o src/BioRand.RE0/data .      just the loader, for local builds
#
# Pass --build-arg BIORAND_VERSION=$(git rev-parse HEAD) to stamp the loader with its commit (CI and
# tools/build-loader.sh do); without it the loader's version is "unknown".
#
# The mod zip embeds the loader (src/loader), a 32-bit Windows DLL. The loader stage builds it with
# MinGW from the same checkout, so the image always has the loader of the commit it was built from.

FROM debian:trixie-slim AS loader
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake ninja-build g++ g++-mingw-w64-i686-posix \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /w
# The loader's version (biorand/re0#148): this stage has no .git, so CI passes the commit.
ARG BIORAND_VERSION=
COPY src/loader src/loader
# The format tests are portable C++, so they run natively.
RUN cmake -S src/loader -B build/test -G Ninja \
    && cmake --build build/test \
    && ctest --test-dir build/test --output-on-failure
RUN cmake -S src/loader -B build/loader -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake \
        -DBIORAND_VERSION="$BIORAND_VERSION" \
    && cmake --build build/loader \
    && test "$(head -c 2 build/loader/dinput8.dll)" = MZ

# The MinGW build of the tests (guard_test, which needs Windows, and the format tests) under Wine.
# Only the test target depends on this stage, so the image does not need Wine.
FROM loader AS loader-test
RUN dpkg --add-architecture i386 \
    && apt-get update \
    && apt-get install -y --no-install-recommends wine wine32:i386 \
    && rm -rf /var/lib/apt/lists/*
ENV WINEDEBUG=-all WINEDLLOVERRIDES=mscoree,mshtml=
RUN wineboot --init && wineserver --wait \
    && cmake -S src/loader -B build/loader -DWINE_EXECUTABLE=/usr/bin/wine \
    && ctest --test-dir build/loader --output-on-failure \
    && touch /loader-tests-passed

FROM scratch AS loader-dll
COPY --from=loader /w/build/loader/dinput8.dll /

FROM mcr.microsoft.com/dotnet/sdk:10.0-alpine AS source
WORKDIR /w
COPY . /w
COPY --from=loader /w/build/loader/dinput8.dll src/BioRand.RE0/data/dinput8.dll

FROM source AS test
COPY --from=loader-test /loader-tests-passed /tmp/
ENV RE0_REQUIRE_LOADER=true
RUN dotnet test biorand-re0.slnx -c Release -p:RequireLoader=true

FROM source AS build
RUN dotnet publish src/biorand-re0 -c release -o /out -p:PublishSingleFile=true -p:RequireLoader=true

FROM alpine
RUN apk add --no-cache libstdc++
ENV DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=true
COPY --from=build /out/biorand-re0 /usr/bin/biorand-re0
RUN biorand-re0 --version

CMD ["/usr/bin/biorand-re0"]
