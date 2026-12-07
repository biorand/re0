# Image for the biorand-re0 generator agent. The build context is the root of
# the repository, with the lib/biohazard-utils submodule checked out.
#
# The mod zip embeds the loader (src/BioRand.RE0/data/dinput8.dll), which is a
# Win32 DLL built with MSVC and is not committed. Whatever is at that path in
# the build context is embedded; see biorand/re0#36 for how it gets there.
FROM mcr.microsoft.com/dotnet/sdk:10.0-alpine AS build
WORKDIR /w
COPY . /w
RUN dotnet publish src/biorand-re0 -c release -o /out -p:PublishSingleFile=true

FROM alpine
RUN apk add --no-cache libstdc++
ENV DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=true
COPY --from=build /out/biorand-re0 /usr/bin/biorand-re0
RUN biorand-re0 --version

CMD ["/usr/bin/biorand-re0"]
