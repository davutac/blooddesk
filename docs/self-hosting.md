# Running your own server

A [visit with a code](usage.md#over-the-internet) needs a server that introduces the two computers.
Normally that is `exchange.blooddesk.app`, with `stun.cloudflare.com` to find out what a router shows to
others. You can run both yourself. Everything else about BloodDesk works without a server.

It only introduces them. Screen, sound and input travel directly between the two computers, so the
smallest server you can rent is enough, and it needs no database. It is no relay: where
[two networks block a direct connection](usage.md#over-the-internet), your own server does not help.

## Set it up

You need a Linux server with a public IPv4 address, [Docker](https://docs.docker.com/engine/install/)
and a domain name.

1. Point a name such as `desk.example.com` at the server. If your DNS provider can put a proxy in front
   of it, as Cloudflare does with the orange cloud, turn that off: it does not pass on UDP.
2. Open these ports in its firewall:

   | Port | For |
   |---|---|
   | 80 and 443, TCP | codes, and the certificate, which Caddy gets and renews by itself |
   | 3478, UDP | telling a computer which address its router shows (STUN) |

3. Start it:

   ```sh
   git clone https://github.com/davutac/blooddesk.git
   cd blooddesk/exchange
   echo "DOMAIN=desk.example.com" > .env
   docker compose up -d --build
   ```

4. On **both** computers, with a version of BloodDesk that has this setting, open Settings in BloodDesk, click **Change** next to Server, type
   `desk.example.com` and save. To go back, save it empty.

From then on, those computers use neither `exchange.blooddesk.app` nor `stun.cloudflare.com` for codes.
Both sides have to name the same server, or the code is not found.

To see whether it works, run `curl -I https://desk.example.com`. The answer should be `400`, because that
is no question from BloodDesk. If you get an error about the certificate or the connection instead,
`docker compose logs caddy` says why.

## Update it

```sh
git pull
docker compose pull caddy
docker compose up -d --build
```

Codes that are waiting at that moment stay good: the host leaves them there again. Visits go on, because
they do not use the server.

## Behind your own reverse proxy

If something else already has ports 80 and 443, start only the exchange:

```sh
docker compose up -d --build exchange
```

Then have your proxy forward the domain to `http://127.0.0.1:8787`. It has to speak HTTPS, set
`X-Forwarded-Proto`, and add the visitor's address to the end of `X-Forwarded-For`, or everyone shares
one limit. With nginx:

```nginx
location / {
    proxy_pass http://127.0.0.1:8787;
    proxy_set_header Host $host;
    proxy_set_header X-Forwarded-Proto $scheme;
    proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
}
```

If that is not on port 443, add the port in Settings, as in `desk.example.com:8443`. UDP port 3478 has to
reach the exchange directly.

## Good to know

- **Who can use it.** Anyone who knows the name. The [limits](building.md#the-exchange) are the same as
  at `exchange.blooddesk.app`, so nobody can guess codes or take all the room.
- **What it sees.** The IP address of both computers and that they have the same code, but not the code or
  the messages. It keeps them in memory, and writes neither to a disk or a log.
- **Certificates.** It has to be one that both computers trust. Caddy's come from Let's Encrypt or
  ZeroSSL, which list every name they give one to in public.
- **Docker Desktop and rootless Docker** may hide where requests come from. Then everyone shares one limit,
  and STUN gives wrong answers. Use Docker Engine on Linux.
