# Node runs TypeScript as it is, and the server needs no packages.
FROM node:26-alpine
WORKDIR /app
COPY package.json ./
COPY src src
COPY server server
USER node
CMD ["node", "server/main.ts"]
