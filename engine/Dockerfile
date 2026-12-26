# Builds the server and runs it as an ordinary user.
FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake ninja-build git ca-certificates
WORKDIR /src
COPY . .
ARG VERCEL_GIT_COMMIT_SHA=unknown
RUN cmake -S . -B build -G Ninja -DQB_NATIVE=OFF -DBUILD_TESTING=OFF -DQB_COMMIT_OVERRIDE=${VERCEL_GIT_COMMIT_SHA} \
 && cmake --build build --target qb_server

FROM ubuntu:24.04
RUN useradd --system quant
COPY --from=build /src/build/apps/qb_server /usr/local/bin/
USER quant
ENV PORT=8080
EXPOSE 8080
CMD ["qb_server"]
