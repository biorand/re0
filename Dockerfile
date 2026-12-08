# Image for the biorand-re0 generator agent. The build context is the root of the repository,
# with the lib/biohazard-utils submodule checked out.
#
#   docker build .                                                  the image (what the server deploys)
#   docker build --target test .                                    also runs the loader and .NET tests (CI)
#   docker build --target loader-dll -o src/BioRand.RE0/data .      just the loader, for local builds
#
# The mod zip embeds the loader (src/loader), a 32-bit Windows DLL. The loader stage builds it with
# MinGW from the same checkout, so the image always has the loader of the commit it was built from.

FROM debian:trixie-slim AS loader
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake ninja-build g++ g++-mingw-w64-i686-posix \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /w
COPY src/loader src/loader
# The format tests are portable C++, so they run natively.
RUN cmake -S src/loader -B build/test -G Ninja \
    && cmake --build build/test \
    && ctest --test-dir build/test --output-on-failure
RUN cmake -S src/loader -B build/loader -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake \
    && cmake --build build/loader \
    && test "$(head -c 2 build/loader/dinput8.dll)" = MZ

FROM scratch AS loader-dll
COPY --from=loader /w/build/loader/dinput8.dll /

FROM mcr.microsoft.com/dotnet/sdk:10.0-alpine AS source
WORKDIR /w
COPY . /w
COPY --from=loader /w/build/loader/dinput8.dll src/BioRand.RE0/data/dinput8.dll

FROM source AS test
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
