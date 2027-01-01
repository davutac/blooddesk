# Using BloodDesk

**macOS asks for two permissions** on the computer you want to control: Screen Recording to show it,
Accessibility to control it. Home has a button for each, and one to reopen BloodDesk afterwards: macOS
gives a permission to a program only when it starts.

If a switch is on but BloodDesk still says it is not allowed, the switch belongs to an earlier build.
Remove BloodDesk from the list with the minus button and allow it again. Builds signed with a certificate
of the same team keep their permissions, and so do releases. `scripts/package-mac.sh` uses your "Apple
Development" one if you have it.

**Updates.** BloodDesk looks for a newer version on GitHub when it starts and every 10 minutes. When there is
one, "Update" appears in the title bar, next to Settings. It gets the latest version, even if that came out
after BloodDesk last looked, puts it in the place of this one and starts it. Nothing happens without that
click. It ends open connections, so BloodDesk asks once more when there are any. With many tabs open there is
a red dot on Settings instead. The button in there says beside it what it ends, and does not ask. Every release is signed, and one with a wrong signature is turned down. "Look for updates" in Settings turns the looking off, and
`blooddesk update` does it all in a terminal. BloodDesk has to be in a folder it may write to, so not in
the disk image it came in.

- On Windows, "Share in the background" and "Administrator prompts" run a copy in `Program Files`. When the
  window opens and that copy is older, however the newer version got here, BloodDesk replaces it and starts
  the service again. Windows asks for an administrator for that. If nobody allows it, BloodDesk asks again at
  its next start. Visits through the service end with it, and can begin again right away.
- On a Mac, the new version also takes over the part in the background when its window opens, or right after
  `blooddesk update`, and macOS asks nobody for that. While someone is visiting, it waits until they leave.

**Uninstalling** on Windows, from the list of installed apps, also removes what runs in the background, the
helper and the virtual monitor. Windows asks for an administrator if any of them is there. Your settings stay
in `%APPDATA%\BloodDesk`.

**Tabs.** Home is always the first one. It shows this computer with its password at the left,
and all the others beside it.
A computer with an open tab says so there, and leads back to its tab instead of connecting a second time.
A green dot marks the tabs that are connected, and red numbers say for how long, in hours and minutes, as
long as the tabs are wide enough.
Point at a tab for the cross that closes it. The plus, or Command-T, goes there for the next address. Command-W closes a tab, but never Home. On
Windows both work with Ctrl. Drag a tab along the band to put it somewhere else.

**Windows.** Drag a tab out of the band and it hangs from the mouse. Let go outside the window to give
that visit a window of its own, or go back over the band to keep it there. Inside the window it shares the view with what is
there, and gets its own window only if nothing is. "Own window" under Options does
the same. The window has its own options, full screen and statistics. "Attach" puts the
visit back among the tabs, and so does dragging its window by the band onto the tabs. While you hold it there,
a picture of the tab shows the place it will get. Closing the window, or
Command-W in it, ends the visit. Closing the window with the tabs closes the others too.

**Together.** Drag a tab down into the picture of another computer and both share the window. The side of the picture that
is nearest to the mouse is where it goes: left, right, above or below. The others make way while you hold it there, so you
see the place it will get, and it lands there when you let go. Do that again with the next tab, as often as you like.
Visits that share a view have one tab with their names, and there can be several such views.

- Click a picture to give that computer the mouse, the keyboard and the sound. This first click does nothing over there.
  It has a red frame.
- Drag the gap between two pictures to make one larger and the other smaller. Double-click it to make them even again.
- Double-click the bar over a picture, or click the two arrows on it, to enlarge that one for a while. It gets all the room, and
  the others fold up. They stay connected. Double-click again or click "Shrink" to put everything back where it was.
- Drag the bar over a picture to move it to another place in the view. Let go of it over the tabs to give it its own tab
  again, or outside the window to give it a window of its own.
- Terminal, Actions and Options are on the bar over each picture while several share the view, and not at the top right. Using one
  of them picks that computer, too. The bar of a small picture has fewer buttons: enlarge it to have all of them. What they open
  can reach past the edges of the window.
- A [terminal](#terminal) opens below the picture of its own computer, and enlarges that one. "Shrink" puts everything back and hides
  the terminal, and hiding the terminal shrinks the picture again, unless you had enlarged it yourself.
- The arrow on that bar that points up puts the visit back into its own tab, and the cross ends it.
- The button next to Home, which is there with two or more computers connected, does it all at once. "Combine" puts all of
  them into a grid, also those in windows of their own. "Split horizontally" puts those in view one above the other, and
  "Split vertically" side by side. "Unsplit" gives each of them its own tab again. In a narrow window with many tabs there is no room
  for the button.

**Connecting.** Hover over a computer on Home and click Connect, double-click the computer, or select it
with Tab and press Enter. You can also type a computer name or IP address and press Enter. Click an
address under your own computer's name to copy it. If several are shown, each copies separately.

**Text fields.** A right click in a field opens a menu with Cut, Copy, Paste and Select all, and so does a click with
Control on a Mac. The arrow keys, Enter and Escape work in it too. A password shown as dots cannot be cut or copied.

**Waking.** A computer under "Recent connections" that sleeps can be woken from here (Wake-on-LAN). Hover over it and
click Wake. BloodDesk calls it every 5 seconds until it finds it again or a visit to it begins, for up to 90 seconds.

- The button is there once you have visited that computer by name or address, with a version on both sides that knows
  about waking, and while your computer remembers an address of it. During the visit it says which hardware addresses its network cards have, and your computer remembers them.
  Visitors with a code never get them.
- Both have to be on the same network. Tailscale and the internet do not carry the call.
- The computer has to allow it. On a Mac that is "Wake for network access" in System Settings, under Energy or in the
  options of Battery. On Windows, allow the network card to wake the computer in Device Manager, under Power Management,
  and turn on Wake-on-LAN in the BIOS if it has a setting for that. A cable works best: over Wi-Fi many computers do not wake.
- Some computers can also be turned on that way, but BloodDesk only shows up again once it runs there. On Windows
  "Share in the background" sees to that before anyone signs in. One without a monitor may need the
  virtual one from Settings too.
- A Mac that uses another private Wi-Fi address than during your last visit does not hear the call until you visit it again.

### Tailscale

If both computers are in the same [tailnet](https://tailscale.com/docs/concepts/tailnet), they find each other
wherever they are. Home lists the others under "On Tailscale", and you connect as you would on your own network.
There is nothing to set up in BloodDesk, but both computers need a version that knows about Tailscale. You can also
type a computer's Tailscale name or address.

- **Who is listed.** Macs and Windows computers that are online and on which BloodDesk is running and shared. A computer
  that is on your own network too is only listed there, because that way is shorter. It usually takes about ten seconds
  until one shows up, and half a minute if it has only just joined the tailnet.
- **Passwords.** A tailnet can have other people in it, so it does not count as your own network, and they need the
  password. "No password on Tailscale" in Settings lets people in without one, on the computer that they visit. It is off
  until you choose whom you mean, and only there while Tailscale is running. It only counts for the account that is
  signed in when you choose, not for another one that is signed in here later.
  - "My devices" are those signed in to the same Tailscale account as this computer. Devices of other people still
    need the password. So do devices with a [tag](https://tailscale.com/docs/features/tags), because they belong to nobody.
  - "Everyone" is every device in your tailnet, whoever it belongs to and also with a tag. That includes those added
    later. Only devices [shared](https://tailscale.com/docs/features/sharing) with you from another tailnet still need
    the password.
  - Whoever uses one of those devices gets in, also with another user account on it. So does everyone whose traffic it
    passes on under its own address, which a router can be set up to do. Turn it on only if that is fine for all of them.
  - It also takes the people in your tailnet for people you trust. Whoever runs the
    [exit node](https://tailscale.com/docs/features/exit-nodes) that this computer uses could pass for one of your devices.
  - If this computer has a tag itself, everyone needs the password.
  - A device you have just added or removed is usually known within half a minute, or three minutes if the connection to
    Tailscale's servers has just been lost. Turning the setting off does not end a visit that is already running.
  - Everyone needs the password when it is not certain whose device it is: while Tailscale does not answer, while it
    cannot reach its own servers, and while another VPN on this computer uses addresses that start with 100.64 to 100.127 too.
- **Subnet routers.** If one on your own network lets the tailnet into it, whoever comes that way has the
  [address of the router](https://tailscale.com/docs/features/subnet-routers#disable-snat). To BloodDesk they are on your
  own network, and "No password on this network" lets them in without one.
- **Before anyone signs in** to a Windows computer, it is only there over Tailscale if Tailscale is set to
  [run unattended](https://tailscale.com/docs/how-to/run-unattended) on it.
- **What BloodDesk asks.** It has Tailscale's own program say who is in the tailnet, every 30 seconds while the window is
  open. Then it asks up to 64 of those computers directly, your own first, whether BloodDesk is there. In the same way
  your computer tells its name to whoever asks it on UDP 47801. Visits need UDP 47800. The tailnet's
  [access rules](https://tailscale.com/docs/features/access-control/acls) decide who may reach the two. While
  "No password on Tailscale" is not off, BloodDesk also asks Tailscale's program every 30 seconds whose devices are there,
  without a window too. During a visit over the tailnet it asks every 5 seconds for the statistics, while they are on.
- **If a computer is missing**, `blooddesk find` lists what BloodDesk finds, in a terminal. With more than 64 Macs and
  Windows computers online, some are never asked, but you can still type their name. BloodDesk needs Tailscale's IPv4
  addresses, and does not see a Tailscale in
  [userspace networking mode](https://tailscale.com/docs/concepts/userspace-networking). On Windows, it only looks
  for Tailscale in the folder where programs are installed, usually `C:\Program Files\Tailscale`.

### Over the internet

Use the same version on both computers. Restart an older background host after upgrading.

1. **Host** — Click **Get a code** on Home, and tell the visitor the code, such as `K7QF-2MPA`.
2. **Visitor** — Type it into the Connect field and press Enter.
3. **Host** — A card at the bottom of the screen shows the visitor’s user name and computer. Click the check mark there, or **Allow** on Home.

There’s no password to type, because the host has just let the visitor in. This also goes for a host
that normally asks for one. Click Allow only if you’re expecting that person: they choose the names
their computer shows, so on their own these prove nothing.

A code lasts five minutes and works for one visitor. **Cancel** ends it early, and **Decline**, or the cross on the card, turns the
visitor away. Nothing of the screen is sent before you click Allow. The card comes whatever program is in front, also
when BloodDesk shares in the background without a window, and stays until someone answers or the code runs
out. The blood in it is the time that is left, which also counts down next to the buttons. While the computer is locked, it waits until someone unlocks it. Every visit needs a new code and someone to
allow it, so for unattended access use [Tailscale](#tailscale) or a direct address through another VPN.

Capital letters, spaces and the dash don’t matter when typing a code. If a computer on your network has
a name that reads like a code, the name wins. To reach one that isn’t listed, add the port, as in
`STUDY234:47800`.

**What the online service sees.** The two computers find each other through a small service at
`exchange.blooddesk.app`. It holds one sealed message from each, only in memory, and drops them when
the visit starts, someone cancels or the code runs out. It writes nothing to a disk or a log. The keys
come from the code, which is never sent there, so the service can’t read the messages, change them or
let anyone in. While you use it, it does see the IP address of both computers and that they have the
same code. It runs on Cloudflare, which keeps records of its own: for up to 31 days, a sample of the
requests with the IP address and the time, but not the code or the messages. BloodDesk only contacts
the service once you get or enter a code, and not to go on with a visit. The [source](../exchange) is part of this repository.

**What the address server sees.** A router usually hides which address and port others see. So a
computer behind one also asks `stun.cloudflare.com`, a public server of Cloudflare, which answers with
just that. It sees the public IP address and port, but not the code or the other computer. BloodDesk
only asks it once you get or enter a code, and every 15 seconds until the visit starts, so that the
router keeps the port open. A computer with a public IPv4 address of its own does not ask.

**Your own server.** You can [run both services yourself](self-hosting.md) and enter that server and its
key in Settings, on both computers. BloodDesk then asks neither of the two above. It asks your server for the
address even if this computer has a public one, because that server can also
[carry the visit](self-hosting.md#the-relay) when no direct route works. It does nothing for computers that do
not have its key.

Screen, sound and input never pass through `exchange.blooddesk.app` or `stun.cloudflare.com`. They travel directly between the two
computers, which means that each can see the other’s address.

**How it connects.** BloodDesk reads the network settings on each computer. It can use a public
IPv4 address, ask the local IPv4 router for a temporary port, or use global IPv6 addresses on both
computers. If the host can only connect out over IPv4, the visitor can offer a reachable IPv4 address.
If neither has one, both send to the address that the other’s router shows, which makes most home
routers let the answers in (UDP hole punching). Once you allow the visit, both computers try every
route they have and go on with the first that works. They stay on it unless the connection drops, and then
try all of them again. So if IPv6 is blocked somewhere, IPv4 can still
carry the visit, and the other way round.

**Temporary ports.** Getting or entering a code can ask your own router for a UDP mapping
using [PCP](https://www.rfc-editor.org/rfc/rfc6887.html) or [NAT-PMP](https://www.rfc-editor.org/rfc/rfc6886.html).
BloodDesk requests two minutes at a time and accepts leases from 30 seconds to five minutes.
It renews a lease as needed and requests removal when the last code or visit using that port
ends. After a lost connection it keeps the port for as long as the visitor may come back, and asks for it
again if the router dropped it. If the app quits unexpectedly or the removal packet gets lost, the router’s lease expires
on its own. BloodDesk never requests a permanent rule or maps the ordinary LAN port.

**If it fails.** Some routers, and many mobile and company networks, show a different port to each
destination or block UDP. If even one of the computers is behind one of those, it may take a reachable
IPv4 address on the other side, or IPv6 on both. Without that, try a different network or use a direct
address through a VPN. BloodDesk’s own service is no relay, but [your own server](self-hosting.md#the-relay)
is one. If the connection drops during a visit, both computers [try to go on](#passwords-and-permissions) without a
new code.

### Passwords and permissions

**Getting in.** A computer lets a visitor in with its password. The password is new at every start and
after every visit, unless you set your own. You can also let everybody on your own network in without
a password. That is off until you turn it on. [A tailnet](#tailscale) does not count as your own network. It has a
switch for itself, which is off too.

**If the connection drops.** After 8 seconds without a word from the other computer, a visit keeps the last picture
and tries for five minutes to go on. It needs no password for that, even though the other computer may have a new one
by then: the two agreed on a secret of their own during the visit, which is good for five and a half minutes after
the loss, and the visitor may do what they could before. If the owner disconnects the visitor or turns sharing off in
the meantime, it is no longer good. The same goes for "New password", unless you set your own, and for changing your
own. The visitor then has to start over. Both computers need a version that can do this, otherwise the visit ends
sooner.

A visit [with a code](#over-the-internet) goes on in the same way, without a new code and without anyone clicking
Allow again. "New password" does not change that, because it never had one. The two try the routes that they found
through the code. So it can go on after an outage, but often not after one of the computers has moved to another
network or its router has got another address: that may take a new code. It always does after the other computer or
its BloodDesk has restarted.

When you visit a computer, the password you type shows as dots. The eye next to it shows or hides what you typed.

**Saving a password.** If the owner set their own password, there is a "Save password" box under the field. Tick it, and
once the password has worked, BloodDesk does not ask you for it again on this computer. There is no such box for a password
that changes after every visit.

- It is kept in the Keychain on a Mac and in the Credential Manager on Windows, for your account there. What is kept is not
  the password itself but a key made from it, which only works for that one computer, and only until its owner sets
  another password. Then you are asked again.
- Whoever can use your account on this computer can then visit the other one. "Forget" under "Saved passwords" in
  Settings removes all of them. That is only there while any are saved.

On a first visit, compare the fingerprint in the password prompt with the one in Settings on the other
computer. The button next to the fingerprint in Settings copies it. If BloodDesk warns that the identity
has changed, close the tab unless you can verify the new fingerprint. What you copied before a first visit
stays on your computer. Only what you copy during it reaches the other one.

To set a password, choose "My own" in Settings. The eye shows or hides what you type. Save applies the
change and Escape discards it. Once you have set a password, the pencil on Home opens the editor.

**Wrong passwords.** After five wrong passwords from one address, a computer bans that address: it takes no password from
there any more, not even the right one. The first ban lasts 5 minutes, the next ones 30 minutes, 3 hours and then 24 hours
each. Getting in clears the count, and so does a day without another try.

- "Banned addresses" in Settings on the computer that was visited lists them, with the time that is left. "Unban" lets an
  address try again right away.
- Bans also last when BloodDesk or the computer restarts. They are in `bans.json`, next to the other settings.
- Computers behind the same router or VPN can have the same address, and then a ban is for all of them.
- Only passwords count. Whoever needs none still gets in, and so does a visit that goes on after its connection was lost.
- Someone on your network can take on many addresses and gets five tries from each. So after ten wrong passwords from
  everyone together, the computer also takes its time with every password, wherever it comes from: one second between two
  of them, then two, four and eight, and ten at most. One wrong password is forgotten every minute. During such an attack
  you wait in line with the others, and see "Checking the password" for longer.
- A password that changes also changes after ten wrong ones from everyone together. If you set your own, make it long.
- The password you set is not stored on the computer, only a salted Argon2id hash of it. Neither of them is ever sent:
  who connects proves to know the password with an answer that is good for that one connection.

**Who is visiting.** The computer you visit shows your user name along with the name of your computer, as in
`ann (DESKTOP-7QX)`. It gets the user name you sign in to your computer with, and keeps that along with what
its owner decides for you, such as permissions. Others on your network who look for computers only learn the
name of yours. Someone with an older version shows up with the computer's name alone.

**Several visitors.** Up to eight people can be in the same computer at once. They see the same picture,
which is as large as the largest of their screens can use and as heavy as the slowest of their
connections carries. They share one mouse and one keyboard, and choosing a display or a size changes it
for everyone. It shows a monitor that all of them may see, if there is one. Home shows who is there, each
with a "Disconnect" of their own. So does the menu of the drop in the menu bar, or next to the clock on
Windows, while BloodDesk shares in the background.

**Who comes and goes.** When someone connects or disconnects, a drop of blood at the bottom of the screen
spreads into a pill that says so for a few seconds, whatever program is in front and whether BloodDesk has a
window open or not. Several of them stack up, the newest at the bottom. They take neither clicks nor the
keyboard, and only fade when the system asks for less motion. While the computer is locked, they wait until
someone unlocks it.

**Permissions.** The computer being visited decides whether a visitor may control it, share the clipboard,
hear its sound, [exchange files](#files) with it and open a [terminal](#terminal) on it. Control is the mouse, the keyboard
and the [actions](#actions) together. Settings has the five switches for everyone new. File transfer and Terminal are
off there until you turn them on, also after an update. While someone is connected, Home has the same five just for
them, and BloodDesk remembers that for their next visit. A visitor can switch the first three off for themselves under
Options, which is remembered for each computer, but nobody gets more than the other computer allows. An eye in
the tab of a visit means that you can only watch. Whoever sits at that computer comes first: while they use
their mouse, and for a second after, the visitor's mouse does nothing there.

Versions up to 0.6.2 had one switch for the mouse and one for the keyboard. Where only one of them was on,
Control is off after the update. Where both were on, Control is on, also for visitors you decided about before,
and they can now use the actions too, such as a restart. Switch Control off for whoever should not.

**Monitors.** With more than one monitor, the computer being visited also decides which of
them a visitor sees. "Monitors" under the permissions in Settings opens a menu for everyone new: a plan of the
monitors as they stand on the desk, and a switch for each. A click on the plan does the same. While someone is
connected, the button with the monitor next to their other permissions on Home opens the same menu just for them,
and BloodDesk remembers that too. There it also says which one they are viewing now. It takes effect at once, and a
visitor does not even learn that there are others.

- At least one monitor always stays shared. The last one cannot be switched off.
- As long as all of them are shared, one you connect later is shared too. Once any is private, a new one stays
  private until you share it. "Share all" goes back to sharing everything, also what comes later. On Windows a
  monitor can count as a new one after it was plugged into another port.
- If you unplug the only monitor that someone may see, the others do not take its place. The visitor gets no picture
  and no sound and controls nothing, until you share another one or that one is back.
- When several visitors have no monitor in common, those who may not see the one on show wait in the same way.
- The virtual monitor is made for visitors, so it is always shared.

While another program is in front, the click that brings BloodDesk back only does that. The remote computer
gets the ones after it.

**The pointer.** A visitor who uses the mouse sees it in the shape it has over there: a hand on a link, a bar
in text, nothing where a program hides it. Without the mouse it keeps a shape of its own. Windows has no
pointer on a computer without a mouse, so there BloodDesk turns on Mouse Keys while a visitor uses the
mouse, and off again afterwards. Meanwhile the number pad moves the pointer when Num Lock is off.

**Pointing.** A visitor who may not control the computer, or switched that off for themselves, can still show
what they mean: click somewhere in the picture, or hold the button down and drag. Whoever sits at that computer
sees a pointer there with the visitor's user name, or both names if that computer has an older version, in a
colour that this connection got at random. It disappears five seconds after the visitor lets go, or when
someone there clicks on it. That click also reaches what is under the pointer. Both computers need a BloodDesk that knows about pointing.
A visitor who does not want that switches off "Show my pointer" under Options. A click in the picture then
does nothing while they do not control the computer. It can be changed at any time, and is remembered for each computer.

**Picture.** Fast favours speed, Quality favours sharp text, and Auto follows the connection. Auto sends 60
pictures a second, and up to 120 when both screens show that many, the picture has at most five megapixels
and the connection carries the extra bits, so that none of them is less sharp. AV1 is used when both
computers have it in hardware, otherwise HEVC (also called H.265), and H.264 when they have neither in common.
H.264 is for older computers. It looks a little less sharp on the same connection, and comes without HDR, with at most
60 pictures a second, or 30 in 4K, and no larger than 4096 × 2160, or 1920 × 1080 if one of the graphics chips takes no
more. When several people look at the same screen, all of them get the best one that every one of their computers can
show.

**Without a graphics chip for it.** The graphics chip of the shared computer has to encode one of the three, and the other
one has to decode the same. On Windows, where a chip cannot do any H.264, the processor does it instead. That is the very
last choice: two computers with a codec in common in their chips never use it, and a chip that has H.264 but is busy or
fails does not count as one without. It is slower, and text looks a little less sharp.

- The picture is at most 1920 × 1080, with 30 pictures a second. On a slow processor fewer come, and then smaller ones, so
  that it neither falls behind nor has no time left for anything else. Quality keeps the size longer and shows
  fewer pictures instead.
- On a fast desktop computer from 2025, encoding and decoding together kept about half of one processor core busy, and the
  delay was much the same as with the graphics chip. How well it goes on a computer that is old enough to need it has not been
  measured. Expect a warmer computer, a louder fan and a battery that empties faster while much of the picture moves.
  Nothing is sent while it stands still.
- The computer still needs a graphics chip with a driver for Direct3D 11 that handles video. Many virtual machines have
  none.
- Nobody can join a visit if the processor of someone who is already there, or of the shared computer, would have to take
  over from its graphics chip for that.

The statistics say "H.264 in software" while either computer does this.

**HDR.** When the display being shared is in HDR and one of your screens can show HDR, the picture comes in
HDR, in ten bits. White stays as bright as the rest of your screen, and only what is brighter than white
over there is brighter here. A virtual monitor switches to HDR by itself for such a visit, given Windows
11 22H2 or newer. A real monitor stays the way its owner set it. A Mac shares in HDR whenever its display
can show it. Quality then gives up some sharpness at the edges of coloured text, so for that turn "HDR"
off under Options. The statistics say "HDR" next to the codec while it is on.

**Resolution.** Options lists the sizes a Windows computer's display can take. BloodDesk remembers your
choice for each computer, and gives the display its own size back when the visit ends. A computer without
a monitor takes the size that suits your screen by itself. Changing it needs the Control permission.

**Virtual monitor.** Windows draws only 12 to 28 pictures a second for a computer without a monitor.
Settings there offers a virtual one: it appears when someone visits, in the size of their screen, and
goes away seconds after they leave, or once Windows reports that a real monitor is connected. A computer that was
started without a monitor may need it to be visited at all, because Windows may not use the graphics chip until then.
The first visitor waits for it for up to 12 seconds, and is turned away if there is no display at all by then. Until a visit needs it, Windows does not see a second graphics adapter. Turning it on installs BloodDesk's own display driver, so Windows
asks for an administrator. The driver is not signed by a company. BloodDesk makes a certificate for it
on that computer, has Windows trust it, and throws the key away, so nothing else can be signed with it.
Turning it off removes the driver and the certificate. `blooddesk monitor on` and `off` do the same.

**Administrator prompts.** Windows hides these prompts and its lock screen from ordinary programs, and
keeps programs that run as administrator out of their reach. With "Administrator prompts" on in Settings,
visitors can see and use all of them, as far as you allow them to control the computer. Turning it on asks
for an administrator once. It copies BloodDesk to `Program Files` and registers a helper there, which
Windows starts for a visit and which ends with it. The helper takes no orders from the network, only from
a program that is identical to it, so it has to be updated along with BloodDesk. Keep in mind that whoever knows
the password can then do everything an administrator can. So can a malicious program that already runs on that
computer under your account, because it can get into BloodDesk and answer these prompts through it.
`blooddesk helper on` and `off` do the same.

**In the background.** With "Share in the background" on in Settings, a computer can be visited without
the window being open. While this is on, "Share this computer" stays the way you left it, also after a
restart.

- On Windows it starts with the computer, so visitors get in before anyone has signed in. Turning it on
  asks for an administrator once. It copies BloodDesk to `Program Files`, registers a service there and
  lets that copy through the firewall on private networks. "Administrator prompts" comes along, because
  nobody could use the sign-in screen without it. While nobody is signed in, BloodDesk runs with the
  rights of Windows itself.
- On a Mac it starts when you sign in, and never shows in the Dock. macOS lists it under Login Items,
  where it can be turned off too.

While it is on, a drop of blood in the menu bar, or next to the clock on Windows, shows it. The drop is grey
while nobody can connect, and has a green dot while someone is connected. Its menu says who that is, has a
"Disconnect" for each of them, opens BloodDesk and turns "Share this computer" on and off. On Windows a click on
the drop opens BloodDesk, and a right click the menu. Windows
puts new icons under the small arrow there; drag it out to always see it. It shows up once the owner has
signed in, and if someone was visiting at that moment, once they have left.

Set your own password for this: nobody can read a new one off a screen they are not at. A computer that
sleeps cannot be reached until something wakes it, such as "Wake" on another computer on its network.
`blooddesk service on` and `off` do the same.

**Statistics.** "Statistics" under Options puts numbers over the picture, new ones every second. Where there
are two, as in "18.0 ms, up to 31.2 ms", the first is the usual one and the second the worst of that second. A dash
means that there was nothing to measure. Skipped frames and packet loss are a second behind, because what seems to be
missing may only be late.

| | |
|---|---|
| Picture | Its size and codec as it arrives, with "HDR" while that is on. A slow connection makes it smaller |
| Frame rate | The frames that arrived, and the most there could be. A frame is only sent when something changes, so a still screen shows close to 0 fps. "Skipped" ones were replaced by a newer one before your screen could show them |
| Bitrate | What the picture takes, and what the other computer thinks the connection carries. A busy picture that looks blurry while both are low means a slow connection |
| Delay | From the capture over there to the screen here |
| Encoding | The part of it until the other computer had the frame ready to be sent |
| Transfer | From then until all of it was here, with what had to be sent again and the wait for earlier frames that were not complete |
| Decoding | Until this computer had unpacked it |
| Display | Until your screen showed it |
| Round trip | To the other computer and back, for a tiny packet |
| Route | "direct", or "relayed" through a [server of your own](self-hosting.md#the-relay) |
| Network queue | How much longer packets take now than at best. It grows when the connection is full |
| Packet loss | Of everything the other computer sent, how much did not arrive the first time |
| Received | Everything that arrives, with sound and what else a visit needs, and how much that was since the visit began |
| Sound | How it arrives: as Opus, or as PCM, which is uncompressed, from a computer with BloodDesk 0.9.0 or older. Then how much of it waits to be played, and how often it ran out since these numbers came up. "Silent" while nothing plays |

Encoding, Transfer and the second number of the bitrate need a version on the other computer that knows about them.

During a visit over [Tailscale](#tailscale) they say how that gets there in place of the route: "direct" is the
quickest, "through a peer relay" goes by way of another computer in the tailnet, and "relayed" through one of
Tailscale's own servers, with the short name of its region. A visit often starts relayed and becomes direct after a moment.

**Sound.** It travels as Opus and takes about 0.3 Mbit/s, or 1.7 if one of the two computers has BloodDesk 0.9.0 or older.
The computer in front of you keeps about 30 ms of it in reserve, and more on a network that
needs it. If each of two computers visits the other, only one of them can be heard at a time, because
otherwise both would hear themselves. You hear the tab in front and every visit in a window of its own, all
at once. Of those in one view it is the one you clicked last. Turn off "Sound" under Options for those you do not want to hear. The slider next to it sets how
loud the others are, 80% to begin with, and BloodDesk remembers both for each computer. It changes nothing over there.

**Full screen** goes on and off with Control-Command-F on macOS and Ctrl+Alt+Enter on Windows, at home as
well as during a visit. A button near the top right corner leaves it too. Over a remote screen it goes away
after a moment, and comes back when you move the mouse into that corner.

### Actions

The lightning bolt next to Options has the other computer do something that the mouse and the keyboard cannot
do, or not from afar. It lists only what that computer can do right now, and takes the Control permission. Both
computers need a version that knows about actions, except for Refresh picture, which works with older ones too.

| | Windows | Mac |
|---|---|---|
| Ctrl+Alt+Del | with "Administrator prompts" on | |
| Lock screen | yes | yes |
| Type clipboard | yes | yes |
| Block input | with "Administrator prompts" on | |
| Refresh picture | yes | yes |
| Restart | yes | once its owner has allowed it |

- **Ctrl+Alt+Del.** The keys themselves work too where your own computer lets BloodDesk have them, which
  Windows does not. It is missing where a policy of that computer (Software Secure Attention Sequence) keeps
  services from it.
- **Type clipboard** types the text you copied, up to 4 KB, for places where pasting does not work, such
  as a sign-in screen. A click, a key or another action from a visitor stops it, so that the rest does not end
  up somewhere else. The clipboard over there stays as it was, so this does not need its permission.
- **Block input** keeps the mouse and the keyboard of that computer from doing anything, so that nobody there
  gets in the way. It stays red while it is on. It ends with the visit, when its owner takes back Control or
  switches "Administrator prompts" off, and when someone there presses Ctrl+Alt+Del.
- **Refresh picture** has the whole picture sent again, in case something in it looks wrong. It changes nothing
  on the other computer and needs no permission.
- **Restart** asks you once more. On Windows, work that was not saved over there is lost. On a Mac, a program
  with unsaved work can stop the restart. The first time, macOS asks at the Mac whether BloodDesk may control
  "loginwindow", and someone has to allow that there within a minute, while the visit goes on.

After a restart BloodDesk tries for five minutes to connect again, and may ask for the password if you have not
[saved it](#passwords-and-permissions). That takes a
Windows computer with "Share in the background" on, visited by name or address, and either a password its owner
chose or none at all. Otherwise someone has to be there before you can connect again. A visit with a code always
takes a new one.

### Files

**To the other computer.** Drag files or folders from your computer onto the picture. The other computer then has them at its own pointer, with
the icon and the name of what you hold, as if someone there had picked them up. If other windows cover part of BloodDesk, it comes to the front as soon as the files are over the picture. Folders open and windows take them
as they do for any other file. Let go, and they land exactly there. Leave the picture with them, and nothing happens.

Or copy them on your computer and paste them in the picture, as if they had been copied over there: right-click into a folder
or on one and choose Paste, take it from the menu, or press Ctrl+V or Command-V. They land in the folder that you paste into.
If you switched off under Options that these keys are swapped between a Mac and Windows, it takes those of the other computer.

**From the other computer.** Copy files or folders in the picture, and paste them in a folder or on the desktop of your own
computer, with the menu or the keys. They cannot be dragged out of the picture.

Both are only there where that computer allows it: "File transfer" is a permission of its own for both ways, and is off until
its owner turns it on. Copying and pasting needs the Clipboard permission as well. Both computers need a version that knows
about files.

- **How it goes.** A card on the screen fills from left to right. It says what is coming from whom, how much of it
  is there and how long the rest takes. When it is done, it says so and goes. What you send you also see in the title bar, and
  what you take from the other computer has a card on both screens, so that the people there see it as well. Several cards
  are a stack with the newest in front, or whichever asks something. Move the mouse over it, and it opens into a list.
- **Where the cards are.** Each computer has its own place for them, under Transfer pop-ups in its Settings: a corner of the
  screen, or the middle of its upper or lower edge, which is where they are until you choose. Cards that are there already slide
  to the new place. The card that asks whether [a visitor with a code](#over-the-internet) may come in is there, too.
- **What is pasted** is what was copied last, on either computer. If someone copies something over there after you copied your
  files, that is pasted, as always. On your own computer your files stay until you clicked or pressed a key in the picture after you
  copied them, so nobody over there can put others in their place before that. Each computer learns that files were copied on the other one, but not which, until they are
  pasted. An empty file stands in for them on its clipboard, and is gone again as soon as it was pasted somewhere. If something
  else is copied in the moment between that and the first file, nothing comes, and BloodDesk says so. If both of you copy files
  at the same moment, those of the visitor count.
- **Who can paste.** What you copied is sent only after you clicked or pressed a key in the picture, and after you copied it. For ten
  seconds from then on the other computer can have it, whatever the click or the key was for, as yours cannot tell what it did
  there. So copy files only while you visit computers that may have them, or switch off Clipboard for yourself under Options. The
  other way, you can paste whatever is copied over there during your visit, also by the people there, and nothing that was copied
  before it. Programs on your computer can, too. Each time, a card over there shows it.
- **Where to paste.** Anywhere that Explorer or Finder pastes files. With another program in front, such as a mail, Ctrl+V in the
  picture has the people over there asked where to save them, and so it does where you may not use the clipboard or the keyboard.
  The menu of such a program only gets the empty file, and on your own computer so do the keys. With Clipboard switched off for
  yourself under Options, only dragging works.
- **Cancel** on either card stops it, and so does the cross in the visitor's title bar. What came until then is removed, except
  for files that someone changed in the meantime. Only in a folder on Windows, files that Explorer has finished by then stay.
- **Without Control** a visitor cannot put anything anywhere over there. The people at the other computer are asked instead, and
  can decline, choose a folder or save it to Downloads. They have two minutes. The same happens where a program does
  not let BloodDesk drag anything over it. The question says how many programs are among the files, also within folders. Whoever
  was told no twice in a row has to wait before the people there are asked again, longer each time, up to a minute.
- **A bad connection** does not end it. It waits as long as [the visit does](#passwords-and-permissions), and then goes on
  where it was. What was pasted just before it was lost comes, too. Both can cancel while it waits.
- **Changed files** end it. When someone saves a file after it was picked up and before the last of it was read, what arrives would be
  part old and part new, so it does not go on. Drop or paste it again to send it as it is now. A file that is saved
  after that, but before the card says that all is done, arrives as it was before.
- **Names.** What has a name that is taken gets a number, and nothing is replaced. Only when files are dropped, not
  pasted, into a folder on Windows, Explorer asks over there whether to replace what is there already. Characters that the other
  system does not take in names, such as `?` and `:` on Windows, become `_`, and names that Windows keeps for itself,
  such as `con`, get one in front. Characters that nobody sees are left out where they could make a file look like
  another one. Of several files that go to a Mac, the card says how many are hidden there, as their names start with a dot. On Windows, folders whose paths are too long to be dragged, 260 characters or more, are asked about as without Control.
- **Care.** What arrives is marked as coming from another computer before there is anything in it, so the system checks programs before it runs them, as it
  does with downloads.
- **On a Mac**, the system may ask once whether BloodDesk may use the desktop, Documents, Downloads or another disk, when the
  first file goes there or comes from there. The file waits for the answer.

Up to 10,000 files and folders go at once. Links within a folder are left out, and so are dates and notes about who may read a
file.

Whoever has this together with Control can take every file that the person who shares the computer can open. Give it to people
you trust with that.

### Terminal

"Terminal" in the title bar opens a terminal of the other computer below its picture. While several computers share
the view, it is on the bar over each picture instead. It is only there where that computer allows it: "Terminal" is
a permission of its own, needs no Control, and is off until its owner turns it on. Both computers need a version that
knows about terminals.

It runs the shell of whoever shares the computer: the one they use on a Mac, and Windows PowerShell on Windows.
Every visitor gets terminals of their own, up to eight, which nobody at that computer sees.

- **Tabs.** The plus in the strip opens another one, and pulling a tab sideways puts it in another place. A tab is
  called what the program in it calls itself.
- **Windows of their own.** Pull a tab out of the strip and let go to give that terminal a window. Drop the window
  on the strip, where a picture of the tab shows the place it will get, or press "Attach" in its title bar, to make
  it a tab again. Without a strip, hold it at the bottom of the picture and one comes up. Closing the window ends the
  terminal.
  Up to seven can have one at a time. In full screen the tabs stay in the strip.
- **Size.** Pull the edge between the picture and the terminals up or down.
- **Hiding.** "Terminal" in the title bar hides them and shows them again, and so does the one under Options. What
  runs in them goes on. The cross on a tab ends that one, along with what runs in it, and so does `exit`.
- **Keyboard.** A click into the terminal or into the picture decides which of the two gets the keys. In the
  terminal, Command-T opens another one and Command-W ends the one in front. On Windows those are Ctrl+Shift+T and
  Ctrl+Shift+W. Ctrl+Tab goes to the next one on both, and with Shift to the one before.
- **Copy, paste and find** are Command-C, V and F on a Mac, and Ctrl+Shift+C, V and F on Windows, where the keys of its
  own terminal work too: Ctrl+V and Shift+Insert paste, and Ctrl+C and Ctrl+Insert copy if something is selected.
  With nothing selected, Ctrl+C stops what runs, as always. The right mouse button copies what is selected on
  Windows, or pastes. Where a program there uses the mouse itself, hold Shift for that. They all use the clipboard
  of the computer in front of you, so they need no permission. Pasting several lines asks first. A program over
  there can only put something on your clipboard by itself while the clipboard is shared. Programs there that have
  a use for Ctrl+V themselves do not get it from Windows: in Vim, Ctrl+Q does the same.
- **More keys.** A program that fills the whole terminal, such as an editor, gets those for scrolling itself, but for
  the ones with Command.

  | | Mac | Windows |
  | --- | --- | --- |
  | Select all | Command-A | Ctrl+Shift+A |
  | Next thing found, or the one before | Command-G, Shift-Command-G | Enter, Shift+Enter |
  | Scroll by a line | Option-Command with Page Up, Page Down | Ctrl+Shift+Up, Ctrl+Shift+Down |
  | Scroll by a page | Shift or Command with Page Up, Page Down | Shift or Ctrl+Shift with Page Up, Page Down |
  | Scroll to the top or the end | Command-Home, Command-End | Ctrl+Shift+Home, Ctrl+Shift+End |
  | Larger, smaller or usual letters | Command with +, - or 0 | Ctrl with +, - or 0 |
  | Go to a tab, with 9 for the last | Command-1 to 9 | Ctrl+Alt+1 to 9 |
  | Next tab, or the one before | Shift-Command-] and [ | Ctrl+Tab, Ctrl+Shift+Tab |
  | Clear | Command-K | Ctrl+L, which the shell does |
- **Links** open in the browser on your own computer, but only those to websites.

Terminals end with the visit, and at once when the owner takes the permission back. "Terminal disabled" then lies
over what they said last. That can still be read, scrolled and copied, and whatever you type goes nowhere. If only
the [connection drops](#passwords-and-permissions), they go on and show what they missed once the visit is back.

Whoever has a terminal can do whatever the person who shares the computer could do there, such as read and
delete their files, without anything of it on the screen. Give it to people you trust with that, and think twice
before you turn it on for everyone new while others get in without a password. On Windows it never has the
rights of an administrator just because "Administrator prompts" or "Share in the background" is on, only if you
start BloodDesk itself as administrator. Before anyone has signed in there is no terminal, nor in a visit that
began then, until all visitors have left once.

`blooddesk --help` lists what it can do in a terminal, such as sharing without a window.
`blooddesk connect CODE` visits over the internet, like typing the code on Home.

## Limits

- Ordinary connections by name or address need an IPv4 route to the host, normally on UDP 47800.
  [Visits with a code](#over-the-internet) can also use IPv6 and use separate UDP ports.
- Desktop traffic and password proofs are encrypted, with the cryptography of AWS-LC and Argon2. How BloodDesk
  uses them and the way codes work **have not been independently audited**.
- The clipboard carries text up to 4 MB and pictures up to 16 MB as PNG, and [files](#files) of any size. When
  something copied is both, such as cells of a table, only the text goes along. Versions up to 0.6.2 only exchange text.
- What you decide for one visitor is a convenience, not a lock. BloodDesk knows them again by their
  settings, so after deleting those they count as new. Keep someone out with the password, and switch a monitor
  that has to stay private off for everyone new.
- Shortcuts that the system keeps for itself, such as Command-Tab or the Windows key, stay on your side.
- Some versions of Windows need the HEVC or AV1 Video Extension from the Microsoft Store to show either. Without them
  they get H.264.
- Versions that do not know H.264 yet still need AV1 or HEVC on both computers.
- Without "Share in the background", nobody can visit after a restart until someone has signed in and
  started BloodDesk. On a Mac someone always has to sign in first.
- Ctrl+Alt+Del, which some companies ask for at sign-in, takes "Administrator prompts" on that computer.
- The first start on Windows brings up a firewall question. Until an administrator allows BloodDesk on
  private networks, nobody can find or reach that computer. Home says so, and "Allow" there opens the
  firewall for this program on private networks.
- Until "Administrator prompts" is on, a visitor cannot answer the prompt that turns it on. Someone has to
  do that at the computer, or with another remote desktop that runs as a service.
