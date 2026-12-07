# Image for the biorand-re0 generator agent. The build context is the root of
# the repository, with the lib/biohazard-utils submodule checked out.
#
# The mod zip embeds the loader (src/BioRand.RE0/data/dinput8.dll), a Win32 DLL
# built with MSVC that is not committed. CI publishes it from staging as the
# rolling `loader` release; tools/fetch-loader.sh downloads it from there and
# checks its sha256. RequireLoader=true fails the build if it is missing.
FROM mcr.microsoft.com/dotnet/sdk:10.0-alpine AS build
WORKDIR /w
COPY . /w
# After the COPY, so every commit downloads the release again instead of reusing a cached layer.
RUN sh tools/fetch-loader.sh
RUN dotnet publish src/biorand-re0 -c release -o /out -p:PublishSingleFile=true -p:RequireLoader=true

FROM alpine
RUN apk add --no-cache libstdc++
ENV DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=true
COPY --from=build /out/biorand-re0 /usr/bin/biorand-re0
RUN biorand-re0 --version

CMD ["/usr/bin/biorand-re0"]
