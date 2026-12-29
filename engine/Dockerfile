# Builds the server and its database of made-up days, and runs it as an ordinary user.
FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake ninja-build git ca-certificates
WORKDIR /src
COPY . .
ARG VERCEL_GIT_COMMIT_SHA=unknown
RUN cmake -S . -B build -G Ninja -DQB_NATIVE=OFF -DBUILD_TESTING=OFF -DQB_COMMIT_OVERRIDE=${VERCEL_GIT_COMMIT_SHA} \
 && cmake --build build --target qb_server qb_make_demo
# Twelve companies, 30 minutes a day: about 24 MB. With "--days 2 --minutes 390",
# two full sessions, it is about 180 MB.
ARG DEMO="--days 3 --minutes 30 --stocks 12"
RUN build/apps/qb_make_demo --out /demo-db ${DEMO}

FROM ubuntu:24.04
RUN useradd --system quant
COPY --from=build /src/build/apps/qb_server /usr/local/bin/
COPY --from=build /demo-db /srv/demo-db
COPY ask/prepared.json /srv/ask.json
COPY models/demo.qbm /srv/demo.qbm
USER quant
ENV PORT=8080
EXPOSE 8080
CMD ["qb_server", "--db", "/srv/demo-db", "--ask", "/srv/ask.json", "--model", "/srv/demo.qbm"]
