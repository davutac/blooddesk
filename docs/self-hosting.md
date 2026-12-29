# Running your own server

A [visit with a code](usage.md#over-the-internet) needs a server that introduces the two computers.
Normally that is `exchange.blooddesk.app`, with `stun.cloudflare.com` to find out what a router shows to
others. You can run both yourself. Everything else about BloodDesk works without a server.

Your own server can do one thing more: if two networks block a direct connection, it
[carries the visit](#the-relay). Otherwise screen, sound and input travel directly between the two
computers. The smallest server you can rent is enough to begin with, and it needs no database.

## Set it up

You need a Linux server with a public IPv4 address, [Docker](https://docs.docker.com/engine/install/)
and a domain name.

1. Point a name such as `desk.example.com` at the server. If your DNS provider can put a proxy in front
   of it, as Cloudflare does with the orange cloud, turn that off: it does not pass on UDP.
2. Open these ports in its firewall:

   | Port | For |
   |---|---|
   | 80 and 443, TCP | codes, and the certificate, which Caddy gets and renews by itself |
   | 3478, UDP | telling a computer which address its router shows (STUN), and the relay |

3. Start it:

   ```sh
   git clone https://github.com/davutac/blooddesk.git
   cd blooddesk/exchange
   echo "DOMAIN=desk.example.com" > .env
   echo "RELAY_KEY=$(openssl rand -hex 16)" >> .env
   docker compose up -d --build
   cat .env
   ```

   The last line shows the key that was made for [the relay](#the-relay).

4. On **both** computers, with a version of BloodDesk that has this setting, open Settings, click **Change**
   next to Server, type `desk.example.com` and the relay key, and save. To go back, save the server empty.

From then on, those computers use neither `exchange.blooddesk.app` nor `stun.cloudflare.com` for codes.
Both sides have to name the same server, or the code is not found.

To see whether it works, run `curl -I https://desk.example.com`. The answer should be `400`, because that
is no question from BloodDesk. If you get an error about the certificate or the connection instead,
`docker compose logs caddy` says why.

## The relay

Once the host clicks Allow, both computers try every direct route for three seconds. Only if none works does
the visit go through your server. It stays there until it ends, and **Statistics** says "relayed"
next to the round trip. The server passes on encrypted packets. It cannot see or change what is in them,
and they do not tell it the name of your computer.

It only does that for computers that have its key, so that nobody else uses up your traffic. Give the key to
those you trust with that. It does not let anyone into a computer, and a visit that finds a direct route
does not need it. BloodDesk never sends the key, only a proof that it has it. To lock someone out, put
another `RELAY_KEY` into the file `.env`, run `docker compose up -d` again, and type the new one into the
computers that should go on. Without a key in that file, the server relays nothing.

A relayed visit uses your server's traffic, and once in each direction: a picture of 20 Mbit/s is 20 in and
20 out, or about 18 GB an hour in total. There is no cap unless you set one, in megabits a second for all
relayed visits together, in the file `.env`:

```sh
RELAY_MBIT=100
```

Then run `docker compose up -d` again. BloodDesk makes do with what it gets and lowers the quality, but
below about 2 Mbit/s for each visit there is no usable picture.

- One computer can have one relayed visitor at a time. Others can still visit it directly.
- Both computers need IPv4 to reach the relay, and a network that lets UDP out to port 3478.

## Update it

```sh
git pull
docker compose pull caddy
docker compose up -d --build
```

Codes that are waiting at that moment stay good: the host leaves them there again. Direct visits go on, but
relayed ones end.

## Without a domain

At home, or if you have no domain, the server also works without HTTPS. It needs Linux with Docker, such as
a NAS, and nothing else:

```sh
cd blooddesk/exchange
echo "RELAY_KEY=$(openssl rand -hex 16)" >> .env
docker compose -f compose.http.yaml up -d --build
cat .env
```

In Settings, on **both** computers, type its address with `http://` in front, such as
`http://192.168.178.20:8787`, and the key for [the relay](#the-relay) that the last line shows. Without
`http://`, BloodDesk asks over HTTPS and does not find it. If something else has port 8787, put another into
the file `.env`, as in `PORT=8788`.

To visit over the internet, type the public address or name of your router instead, and have the router
forward that TCP port and UDP port 3478 to the server.

- **What you give up.** Whoever can watch the connection sees what the [server sees](#good-to-know), and can
  disturb a code while it is in use. The code itself is never sent, and the messages and the visit stay
  encrypted. They could only try every possible code against what they recorded, which takes an enormous
  amount of computing.
- **A server in the same home as one of the computers** may see that computer's address at home instead of
  the public one. Then a visit from outside may not find a direct route.
- Do not put a proxy in front of this one. It would take everyone for the same computer.

## Behind your own reverse proxy

If something else already has ports 80 and 443, put your domain and a relay key into `.env` as
[above](#set-it-up), but start only the exchange. Also name it when you [update](#update-it):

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

- **Who can use it.** Anyone who knows the name. The [limits](building.md#the-exchange) are the same as at
  `exchange.blooddesk.app`, so nobody can guess codes or take all the room. The relay is only for those who
  have its key.
- **What it sees.** The IP address of both computers and that they have the same code, but not the code or
  the messages. For a relayed visit it also sees when and how much they send. It keeps all of that in memory,
  and writes nothing to a disk or a log.
- **Certificates.** With HTTPS, it has to be one that both computers trust. Caddy's come from Let's Encrypt or
  ZeroSSL, which list every name they give one to in public.
- **Docker Desktop and rootless Docker** may hide where requests come from. Then everyone shares one limit,
  and STUN gives wrong answers. Use Docker Engine on Linux.
