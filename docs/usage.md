# Using BloodDesk

**macOS asks for two permissions** on the Mac that you share: Screen Recording, so that visitors can see the
screen, and Accessibility, so that they can use the mouse and the keyboard.

1. On Home, click "Allow". BloodDesk asks for one permission at a time.
2. In System Settings, under Privacy & Security, switch BloodDesk on for that permission.
3. When Home shows "Reopen", click it. BloodDesk starts again with its new permissions.

If a switch is on but BloodDesk still says that something is not allowed, reopen it. If that does not help,
the switch may belong to an older copy: select BloodDesk in the list, remove it with the minus button and
allow it again.

**Updates.** While its window is open, BloodDesk looks for a newer version on GitHub, when it starts and every
10 minutes. Nothing is installed until you click.

- **On Home**, "Update" appears next to Settings. If connections would end, it asks once more. Where there is
  no room for the button, Settings gets a red dot instead.
- **In Settings**, "Update" starts at once. It says beside the button what will end. "Look now" looks right
  away, and "Look for updates" turns the automatic looking off.

BloodDesk then gets the latest version, puts it in the place of this one and starts it. It checks a signed
list and the download before that, and turns down what does not match. It has to be in a folder that it may
write to, so on a Mac drag it out of the disk image first.

You can also run `blooddesk update` in a terminal. The new version then runs from the next start. The terminal
does not find `blooddesk` by itself, so type the whole path:
`/Applications/BloodDesk.app/Contents/MacOS/blooddesk` on a Mac, or `BloodDesk.exe` with its folder on
Windows.

- On Windows, "Share in the background" and "Administrator prompts" run a copy in `Program Files`. When the
  window opens and that copy is older, BloodDesk replaces it. Windows asks for an administrator for that. If
  nobody allows it, the old copy stays, and BloodDesk asks again at a later start. Visits through the
  background end, and can begin again once it is back.
- On a Mac, the part in the background is updated when the window of the new version opens, or right after
  `blooddesk update`. It waits until all visitors have left. If Settings says that macOS wants you to allow
  BloodDesk under Login Items, do that in System Settings.

**Uninstalling** on Windows:

1. Close BloodDesk.
2. Remove it from the list of installed apps.
3. If Windows asks for an administrator, allow it. That removes the part in the background, the helper for
   administrator prompts and the virtual monitor.

If you see "Uninstall it anyway?", some of these parts are still there. **Choose No and try again with an
administrator. Otherwise the computer may still let visitors in.** Your settings stay in
`%APPDATA%\BloodDesk`.

**Tabs.** Home is always the first tab. It shows this computer with its password at the left, and the others
beside it. A computer that is open in a tab says so there, and a click leads back to that tab.

- A green dot marks the tabs that are connected. Red numbers say for how long, in hours and minutes, if the
  tab is wide enough.
- Point at a tab for the cross that closes it. A narrow tab only has one while it is in front.
- The plus or Command-T goes to Home for the next address. Command-W closes a tab, but never Home. On Windows,
  use Ctrl instead of Command.
- Drag a tab sideways to move it.

**Windows.** To give a visit a window of its own, drag its tab outside the window and let go, or choose "Own
window" under Options. If several computers share the tab, drag the bar over one of the pictures instead.

To put it back among the tabs, click "Attach" in its title bar, choose "Back to tabs" under Options, or drag
its window onto the tabs by the title bar. A picture of the tab shows the place it will get.

Each window has its own options, full screen and statistics. Closing it, or Command-W in it, ends the visit.
Closing the window with the tabs closes all the others too.

**Together.** To see several computers in one window, drag a tab down into the picture of another computer. It
goes to the side of the picture that is nearest to the mouse: left, right, above or below. The others make way
while you hold it there, so you see the place before you let go. Computers that share a view have one tab with
all their names. You can visit up to eight computers at once.

- Click a picture to select that computer. It has a red frame, gets your mouse and keyboard, and is the one
  you hear. This first click does nothing over there.
- Drag the gap between two pictures to change their sizes. Double-click it to make them even again.
- Double-click the bar over a picture, or click the two arrows on it, to enlarge that picture. The others fold
  up but stay connected. "Shrink" or another double-click puts everything back.
- Drag the bar over a picture to move it within the view. Let go over the tabs to give it its own tab, or
  outside the window to give it its own window.
- Terminal, Actions and Options are on the bar over each picture. A small picture shows fewer buttons: enlarge
  it to see all of them.
- A [terminal](#terminal) opens below the picture of its own computer, and enlarges that picture. Hiding the
  terminal shrinks it again, unless you had enlarged it yourself. "Shrink" hides the terminal too.
- The arrow on the bar that points up puts the visit back into its own tab. The cross ends the visit.
- With two or more pictures there is a button with a grid next to Home. If you do not see it, make the window
  wider.
  - "Combine" puts all pictures into one grid, also those from other windows.
  - "Split horizontally" puts pictures one above the other, and "Split vertically" side by side. Both arrange
    the view in front, or all pictures if none share a view there.
  - "Unsplit" gives each computer in the view its own tab again.

**Connecting.** Open BloodDesk on both computers. The one you want to visit has to have "Share this computer"
on. On the other one, open Home.

1. Double-click the computer you want to visit, or point at it and click "Connect". With the keyboard, select
   it with Tab and press Enter.
2. If it is not listed, type its name or IP address and press Enter. Its addresses are on its own Home, under
   its name. A click on one copies it.
3. If you are asked for a password, type the one that Home shows on the computer you visit, or the one that
   its owner has set. On a first visit, [compare the fingerprint](#passwords-and-permissions) too.

**Text fields.** Right-click a field, or Control-click it on a Mac, for Cut, Copy, Paste and Select all. The
arrow keys, Enter and Escape work in that menu. A password shown as dots cannot be cut or copied.

**Waking.** BloodDesk can wake a sleeping computer on the same network (Wake-on-LAN). Set it up while that
computer is still awake. Tailscale and the internet do not carry the call.

1. Allow it on the computer that sleeps:
   - On a Mac, turn on "Wake for network access" in System Settings, under Energy, or under Battery > Options
     on a laptop.
   - On Windows, open the network card in Device Manager and allow it to wake the computer, under Power
     Management. Turn on Wake-on-LAN in the BIOS too, if it has a setting for that.
2. Visit that computer once by name or address. During the visit it tells your computer the hardware addresses
   of its network cards. A visit with a code does not do that.
3. When it sleeps, point at it under "Recent connections" on Home and click "Wake". BloodDesk calls it every 5
   seconds, until it finds it or a visit to it begins, for up to 90 seconds.

A cable works best. Over Wi-Fi many computers do not wake.

If there is no "Wake", visit the computer again by name or address. Both computers need a version that knows
about waking, and Home only lists the last 12 computers. If a Mac uses another private Wi-Fi address than
during your last visit, it may not hear the call until you visit it again.

Some computers can also be turned on this way, but you can only visit them once BloodDesk runs there. On
Windows, "Share in the background" starts it before anyone signs in. A computer without a monitor may need
"Virtual monitor" in its Settings too.

### Tailscale

[Tailscale](https://tailscale.com/docs/concepts/tailnet) connects your computers wherever they are, in a
private network called a tailnet. If both computers are in the same one, BloodDesk needs no setup:

1. Turn on "Share this computer" on the one you want to visit.
2. On the other one, open Home and look under "On Tailscale". You can also type the computer's Tailscale name
   or address.
3. Connect as you would on your own network.

Both computers need a version that knows about Tailscale.

- **Who is listed.** Macs and Windows computers that are online and share themselves with BloodDesk. One that
  is on your own network too is only listed there, because that way is shorter. It usually takes about ten
  seconds until a computer shows up, and half a minute if it has just joined the tailnet.
- **If a computer is missing**, check that it is shared, and that the [access
  rules](https://tailscale.com/docs/features/access-control/acls) of your tailnet let you reach it on UDP
  47800 for visits and UDP 47801 for the list. Then type its Tailscale IPv4 address, which BloodDesk needs in
  any case.
  - BloodDesk asks at most 64 computers, your own first. In a larger tailnet some are never listed, but you
    can still type their name.
  - It does not see a Tailscale in [userspace networking
    mode](https://tailscale.com/docs/concepts/userspace-networking). On Windows, it only looks for Tailscale
    in the folder where programs are installed, usually `C:\Program Files\Tailscale`.
- **Passwords.** Other people can be in your tailnet, so visitors need the password there, also if you have
  turned on "No password on this network". To let some in without one, use "No password on Tailscale" in
  Settings on the computer that they visit. It is off at first. Tailscale has to be running when you choose,
  and the choice only counts for the Tailscale account that is signed in then.
  - "My devices" are those signed in to the same Tailscale account as this computer. Devices of other people
    still need the password, and so do those with a [tag](https://tailscale.com/docs/features/tags).
  - "Everyone" is every device in your tailnet, whoever it belongs to, with or without a tag, also those added
    later. Only devices [shared](https://tailscale.com/docs/features/sharing) with you from another tailnet
    still need the password.
  - **Only turn it on if you trust everyone who can use these devices.** Other user accounts on them get in
    too, and so does everyone whose traffic they pass on under their own address, as a router can. Whoever
    runs the [exit node](https://tailscale.com/docs/features/exit-nodes) that this computer uses could pass
    for one of your devices.
  - A device that you remove from the tailnet usually needs the password again within half a minute. It can
    take longer if Tailscale has just lost the connection to its servers. To be sure, choose "Off". That does
    not end a visit that is already running: click "Disconnect" on Home for that.
  - Everyone needs the password if this computer has a tag itself, and whenever BloodDesk cannot be certain
    whose device it is: while Tailscale does not answer or is offline, or while another VPN on this computer
    also uses addresses that start with 100.64 to 100.127.
- **Subnet routers.** One on your own network can let the whole tailnet into it. Whoever comes that way
  normally has the [address of the router](https://tailscale.com/docs/features/subnet-routers#disable-snat),
  so BloodDesk takes them for someone on your own network. "No password on this network" then lets them in
  without one.
- **Before anyone signs in** to a Windows computer, you can only reach it if "Share in the background" is on
  and Tailscale is set to [run unattended](https://tailscale.com/docs/how-to/run-unattended) there.
- **What BloodDesk asks.** It runs Tailscale's own program to learn who is in the tailnet, every 30 seconds
  while the window is open. Then it asks those computers directly whether BloodDesk is there. A computer that
  is shared answers whoever asks with its name, its system, its port and its public key. While "No password on
  Tailscale" is not off, BloodDesk also asks Tailscale every 30 seconds whose devices are there, without a
  window too. During a visit it asks every 5 seconds while the statistics are on.

### Over the internet

With a code you can visit a computer on another network. Someone has to be there to let you in. Both computers
need the same version of BloodDesk. After an update, open BloodDesk once on the shared computer, so that the
part in the background is updated too.

1. **On the computer you want to share**, turn on "Share this computer". Click "Get a code" on Home and tell
   the visitor the code, such as `K7QF-2MPA`.
2. **On the other computer**, type the code into the field on Home and press Enter.
3. **On the shared computer**, a card shows the visitor's user name and computer. Click the check mark there,
   or "Allow" on Home.

Visitors need no password, even if you have set one. They choose the names that their computer shows, so the
names prove nothing. **Only allow someone you are expecting right now.**

A code lasts five minutes and works for one visitor. "Cancel" ends it early. "Decline", or the cross on the
card, turns the visitor away. Nothing of your screen is sent before you allow it.

The card appears whatever program is in front, also when BloodDesk shares in the background without a window.
It is at the bottom of the screen unless you choose another place under "Transfer pop-ups" in Settings. While
the computer is locked, the card waits, but the time of the code goes on. Once you have allowed the visitor,
the two computers have about 20 seconds to connect. If they do not manage that, get a new code.

Capital and small letters are the same in a code, and you can leave out the dash or type a space for it. If a
computer on Home has a name that reads like a code, the name wins. To reach one that is not listed, add the
port, as in `STUDY234:47800`.

Every visit needs a new code and someone to allow it. To reach a computer that nobody sits at, use
[Tailscale](#tailscale) or its address through another VPN.

**What the online service sees.** The two computers find each other through a small service at
`exchange.blooddesk.app`. BloodDesk contacts it when you get or enter a code, and not again to go on with a
visit.

- **It sees** the IP addresses of both computers, and that they use the same code.
- **It does not see** the code, or what is in the messages that it passes on. They are sealed with keys that
  come from the code, so it cannot read or change them, or let anyone in.
- **It keeps** one message from each computer, only in memory. It drops them when the visit starts, someone
  cancels or the code runs out. If it does not hear about that, they stay until it next clears out what has
  expired. It writes nothing to a disk or a log.

The service runs on Cloudflare, which keeps records of its own. It says that it keeps a sample of all requests
for [at least 31 days](https://developers.cloudflare.com/observability/logs/datasets/). These can include your
IP address and the time, but not the code or what is in the messages. The [source](../exchange) of the service
is part of the BloodDesk repository.

**What the address server sees.** A router usually hides which address and port others see. So a computer
behind one also asks `stun.cloudflare.com`, a public server of Cloudflare, which answers with just that. It
sees the public IP address and port, but not the code or the other computer. BloodDesk asks when you get or
enter a code, and then every 15 seconds until the visit starts, so that the router keeps the port open. A
computer with a public IPv4 address of its own does not ask.

Your screen, sound and input never pass through `exchange.blooddesk.app` or `stun.cloudflare.com`. They travel
directly between the two computers, which means that each can see the other's address.

**Your own server.** You can [run both services yourself](self-hosting.md). Enter the same server and key in
Settings on both computers. Codes then need neither of the two services above. If no direct route works, your
server can also [carry the visit](self-hosting.md#the-relay), still encrypted. It does nothing for computers
that do not have its key.

**How it connects.** Both computers look for every way to reach each other:

- a public IPv4 address, or a temporary port that the router opens, on either side
- IPv6, if both have it
- both sending to the address that the other's router shows. Most home routers then let the answers in. This
  is called UDP hole punching.

The visitor's computer may start trying before you allow the visit. After that, both go on with the first
route that works, and stay on it. If the connection drops, they try all of them again.

**Temporary ports.** When you get or enter a code, BloodDesk can ask your router to open a UDP port for a
short time, with [PCP](https://www.rfc-editor.org/rfc/rfc6887.html) or
[NAT-PMP](https://www.rfc-editor.org/rfc/rfc6886.html). It asks for two minutes, accepts 30 seconds to five
minutes, and renews that for as long as it needs the port. It never asks for a permanent rule, and never opens
the port for visits on your own network.

When the port is no longer needed, BloodDesk asks the router to close it. If the program quits unexpectedly,
the router does not hear that or you are on another network by then, the port closes when its time runs out.
After a lost connection BloodDesk keeps the port for as long as the visitor may come back.

**If it fails.** Try this in order:

1. Get a new code, and check that it is typed correctly.
2. Check that both computers have the right time, the same version of BloodDesk and the same server in
   Settings.
3. Try another network on one of the computers, such as one at home instead of one at work.
4. Use [Tailscale](#tailscale) or another VPN, or [your own server](self-hosting.md#the-relay), which can
   carry the visit.

Some routers, and many mobile and company networks, block UDP or show a different port to everyone. Two
computers can then often not reach each other directly, and BloodDesk's own service does not carry visits. It
helps if one side has a public IPv4 address, or both have IPv6.

If the connection drops during a visit, both computers [try to go on](#passwords-and-permissions) without a
new code.

### Passwords and permissions

**Getting in.** Visitors type the password that Home shows on the computer they visit. You choose in Settings
there what kind it is:

- **Rotating** is the usual one. BloodDesk makes a new password when it starts, and after every visit that
  used the old one. While it shares in the background, opening the window does not change the password.
- **My own** is a password that stays the same. Type one with at least 8 characters and click "Save", or press
  Escape to leave it as it was. Use a long one. Later, the pencil on Home or "Change my password" in Settings
  changes it.

"No password on this network" in Settings lets everyone on your own network in without one. It is off until
you turn it on. [A tailnet](#tailscale) does not count as your own network and has a switch of its own, which
is off too. A [visit with a code](#over-the-internet) needs no password, because someone allows it.

When you visit a computer, the password you type shows as dots. The eye next to it shows or hides it.

On a first visit, compare the fingerprint in the password prompt with the one in Settings on the other
computer. If they are the same, you are talking to the right computer. If BloodDesk warns later that the
identity has changed, **close the tab unless you can check the new fingerprint**. A visit without a password
does not ask you to compare it.

What you copied before a first visit, or before a visit with a code, stays on your computer. Only what you
copy during the visit reaches the other one. With a computer you have visited before, BloodDesk also shares
the text or picture that is on your clipboard when the visit starts. Turn off "Clipboard" under Options if you
do not want that.

**If the connection drops.** After 8 seconds without an answer, the last picture stays on the screen and
BloodDesk tries for five minutes to go on with the visit. You do not need the password for that, even if it
has changed by then: the two computers agreed on a secret of their own, which is good for five and a half
minutes. You may do what you could before. Both computers need a version that can do this.

You have to start over if the owner has disconnected you, turned sharing off or changed their own password in
the meantime. "New password" on Home does the same for a visit with the rotating password.

A visit [with a code](#over-the-internet) goes on in the same way, without a new code and without anyone
allowing it again. "New password" does not change that. It often takes a new code if one of the computers is
on another network by then, and always if the other computer or its BloodDesk has restarted.

**Saving a password.** If the owner has set their own password, tick "Save password" under the field. Once the
password has worked, BloodDesk does not ask for it again on this computer, until the owner changes it. A
rotating password cannot be saved.

- It is kept in the Keychain on a Mac and in the Credential Manager on Windows. What is kept is not the
  password itself but a key made from it, which only works for that one computer.
- **Whoever can use your account on this computer can then visit the other one.** "Forget" or "Forget all"
  under "Saved passwords" in Settings removes all that are saved. It is only there while there are any.

**Wrong passwords.** After five wrong passwords from one address, a computer bans that address. It then takes
no password from there, not even the right one. The first ban lasts 5 minutes, the next ones 30 minutes, 3
hours and then 24 hours each. Getting in clears the count, and so does a day without another wrong password.

- "Banned addresses" in Settings on the computer that was visited lists them with the time that is left.
  "Unban" lets an address try again right away.
- Bans last when BloodDesk or the computer restarts. They are in `bans.json`, next to the other settings.
- Computers behind the same router or VPN can have the same address. A ban is then for all of them.
- Only passwords count. Whoever needs none still gets in, and so does a visit that goes on after a lost
  connection.
- Someone with many addresses gets five tries from each. So after more than ten wrong passwords from everyone
  together, the computer waits between passwords, wherever they come from: 1 second, then 2, 4 and 8, and at
  most 10. One wrong password is forgotten every minute. During such an attack you see "Checking the password"
  for longer.
- The rotating password also changes after ten wrong ones from everyone together, if nobody got in between
  them. One that you have set stays, so make it long.
- The computer does not store the password you set, only a salted Argon2id hash of it. Neither of them is ever
  sent. Whoever connects proves that they know the password, with an answer that is good for that one
  connection.

**Who is visiting.** The computer you visit shows your user name and the name of your computer, as in `ann
(DESKTOP-7QX)`. Someone with an older version shows up with the computer's name alone. **Visitors can change
these names, so do not take them as proof of who it is.**

BloodDesk keeps the name along with what the owner decides for that visitor, such as permissions. Others on
your network who look for computers learn the name of yours, its system, its port and its public key, but not
your user name.

**Several visitors.** Up to eight people can visit a computer at once. They see the same picture and share one
mouse and one keyboard. The picture is large enough for the largest of their screens, and a slow connection of
one of them can make it less sharp for all.

Choosing a display or a resolution changes it for everyone. With others there, that takes the Control
permission, and someone who has just joined can only change the resolution after three seconds. BloodDesk
shows a monitor that all of them may see, if there is one.

To end someone's visit, click "Disconnect" next to them on Home. While BloodDesk shares in the background, the
menu of the drop in the menu bar, or next to the clock on Windows, has that too.

**Who comes and goes.** When someone connects or disconnects, a notice at the bottom of the screen says so for
a few seconds, whatever program is in front and also without a BloodDesk window. Several of them stack up, the
newest at the bottom. They take neither clicks nor the keyboard. While the computer is locked, they wait until
someone unlocks it.

**Permissions.** The computer that is visited decides what visitors may do. Settings has five switches for
everyone new:

| | | At first |
|---|---|---|
| Control | Use the mouse, the keyboard and the [actions](#actions), such as a restart | on |
| Clipboard | Share what is copied | on |
| Sound | Hear the computer | on |
| File transfer | [Send files there and take files from there](#files) | off |
| Terminal | [Run commands](#terminal) as you, even without Control | off |

- **For one visitor.** While someone is connected, Home has the same five switches just for them. BloodDesk
  remembers that for their next visit. It knows visitors by their settings, so **someone who deletes those
  counts as new.** Use the password to keep someone out.
- **For yourself.** As a visitor you can switch off Control, Clipboard and Sound under Options. That is
  remembered for each computer. Nobody gets more than the other computer allows.
- **The eye** in the tab of a visit means that you cannot use the mouse and the keyboard there. Terminal and
  files may still be allowed.
- **Who comes first.** While someone at that computer uses their mouse, and for a second after, the visitor's
  mouse does nothing there. "Block input" is the exception.

Versions up to 0.6.2 had one switch for the mouse and one for the keyboard. Where only one of them was on,
Control is off after the update. Where both were on, Control is on, and those visitors can now use the actions
too, such as a restart. Switch Control off for whoever should not.

**Monitors.** With more than one monitor, you also decide which of them visitors see. Click "Monitors" under
the permissions in Settings for everyone new, or the button with the monitor next to a visitor on Home just
for them. Use the switches, or click a monitor in the plan. It takes effect at once, and on Home you also see
which monitor they are viewing.

- **Hiding a monitor only hides its picture.** Files, the terminal and the clipboard have permissions of their
  own. BloodDesk does not tell a visitor about the other monitors, but programs over there may.
- While all monitors are shared, one that you connect later is shared too. Once any is private, a new one
  stays private until you share it. "Share all" goes back to sharing everything, also what comes later.
  Windows can take a monitor for a new one after it was plugged into another port.
- You cannot switch off the last one. If you unplug the only monitor that someone may see, they get no
  picture, no sound and no control until you share another one or that one is back.
- When several visitors have no monitor in common, those who may not see the one on show wait in the same way.
- The virtual monitor is made for visitors, so it is always shared.

**The pointer.** If you use the mouse of the other computer, your pointer has the shape it has over there,
such as a hand on a link. Where a program hides it, you see none. While another program is in front on your
computer, the click that brings BloodDesk back only does that. The other computer gets the ones after it.

Windows may show no pointer on a computer without a mouse. So BloodDesk turns on Mouse Keys there while a
visitor uses the mouse, and then puts the setting back. Meanwhile the number pad moves the pointer when Num
Lock is off.

**Pointing.** Without Control you can still show what you mean: click in the picture, or hold the button down
and drag. Whoever sits at that computer sees a coloured pointer there with your user name. It disappears five
seconds after you let go, or when someone there clicks on it. **That click also reaches what is under the
pointer.**

Both computers need a version that knows about pointing. If you do not want it, switch off "Show my pointer"
under Options. That is remembered for each computer.

**Picture.** Under Options, "Quality" has three choices:

- **Auto** follows the connection. Start with this one. It sends up to 60 pictures a second. It goes up to 120
  if both screens show that many, the picture has at most five megapixels and the connection carries about 24
  Mbit/s.
- **Fast** favours speed. The picture is at most 1920 × 1200, with up to 120 pictures a second if both screens
  show that many.
- **Best** favours sharp text. It sends every pixel, with up to 60 pictures a second, and needs more data.

A slow connection makes the picture smaller or less sharp, and there can be fewer pictures a second.

BloodDesk picks the video format by itself. It normally takes AV1 if the graphics chips of both computers have
it, then HEVC (also called H.265), then H.264. With Best or HDR it can be HEVC even if both have AV1. H.264 is
for older computers: it looks less sharp on the same connection, has no HDR, and comes with at most 60
pictures a second, or about 30 in 4K. With some graphics chips it is at most 1920 × 1080. When several people
visit the same computer, all get a format that each of their computers can show.

**Without a graphics chip for it.** The graphics chip of the shared computer has to encode the video, and the
one of the other computer has to decode it. On Windows, where a chip has no H.264 at all, the processor can do
that instead. It is the last choice: BloodDesk does not use it just because a chip is busy or fails. The
statistics say "H.264 in software" while either computer does this.

- The picture is at most 1920 × 1080, with 30 pictures a second. On a slow processor it gets smaller or there
  are fewer. With "Best" under Quality it keeps the size longer and shows fewer pictures instead.
- In a test on a fast desktop computer from 2025, encoding and decoding together took about half of one
  processor core. An older computer has more to do. Expect it to get warmer and its battery to empty faster
  while much of the picture moves.
- The computer still needs a graphics driver for Direct3D 11 that handles video. Many virtual machines have
  none.
- You cannot join a visit if the processor of the shared computer, or of someone who is already there, would
  have to take over from its graphics chip for that.

**HDR.** The picture comes in HDR if all of this is true:

- The shared display is in HDR. On a Mac it is enough that it can show HDR.
- Your screen can show HDR.
- Both computers have a 10-bit video format in common. If others are visiting, theirs need it too.

The statistics then say "HDR" next to the format. To switch it off, use "HDR" under Options.

- A real monitor on Windows stays the way its owner set it. A virtual monitor switches to HDR by itself for
  such a visit, on Windows 11 23H2 or newer, or 22H2 with its updates.
- If the edges of coloured text look soft, turn HDR off and choose "Best" under Quality.

**Resolution.** Two things under Options change the size:

- **Size** is how the picture fits into your window: Fit, Stretch or Zoom. It changes nothing over there.
- **Resolution** changes the display of the other computer. It is there for Windows computers and takes the
  Control permission.

BloodDesk remembers the resolution you choose for the first display of each computer. When the last visitor
leaves, it gives the display its own resolution back. A computer without a monitor takes a size that suits
your screen by itself.

**Virtual monitor.** Without a monitor, Windows may draw only a few pictures a second, or nothing at all.
"Virtual monitor" in Settings on that computer adds one for visits. It appears when someone visits, in a size
that suits their screen, up to 2560 × 1600. It goes away a few seconds after they leave, or when a real
monitor is connected.

- The first visitor waits for it for up to 12 seconds. If there is no display at all by then, they are turned
  away.
- Turning it on installs BloodDesk's own display driver, so Windows asks for an administrator. No company has
  signed that driver. BloodDesk makes a certificate for it on that computer, has Windows trust it and throws
  the key away, so nothing else can be signed with it.
- Turning it off removes the driver and the certificate.

`blooddesk monitor on` and `blooddesk monitor off` in a terminal do the same.

**Administrator prompts.** Windows hides these prompts and its lock screen from ordinary programs. It also
keeps BloodDesk from using programs that run as administrator. Turn on "Administrator prompts" in Settings on
that computer, and visitors can see all of this. With the Control permission they can also use it.

Once it is on, **only give Control to people you trust with the whole computer**. That includes everyone who
gets in without a password. Where Windows only asks for a yes, they can do everything an administrator can.
Where it asks for the password of an administrator, they still need that. A malicious program that already
runs under your account could answer these prompts through BloodDesk too.

Turning it on asks for an administrator once. It copies BloodDesk to `Program Files` and registers a helper
there, which only runs during visits. The helper takes no orders from the network, only from a program that is
identical to it. So it has to be updated along with BloodDesk.

`blooddesk helper on` and `blooddesk helper off` in a terminal do the same.

**In the background.** You can visit a computer without its window being open, and on Windows before anyone
has signed in. Set that up on the computer you want to visit:

1. In Settings, choose "My own" under Password and [set one](#passwords-and-permissions). Nobody can read you
   a new password from a screen that they are not at.
2. Turn on "Share in the background".
3. Leave "Share this computer" on. BloodDesk remembers it, also after a restart.
4. Make sure that the computer does not go to sleep, or that another computer on its network can wake it.

Then visit it by name or address, or over [Tailscale](#tailscale). A code does not help here, because someone
has to allow each visit.

- **On Windows** it starts with the computer. Turning it on asks for an administrator once. It copies
  BloodDesk to `Program Files`, registers a service there and lets that copy through the firewall on private
  and company (domain) networks. It also turns on "Administrator prompts", because nobody could use the
  sign-in screen without that: **visitors with Control can then use those prompts too.** While nobody is
  signed in, BloodDesk runs with the rights of Windows itself.
- **On a Mac** it starts when you sign in, so someone has to sign in first after a restart. macOS lists it
  under Login Items, where it can be turned off too.

A drop of blood in the menu bar, or next to the clock on Windows, shows that it is on. It is grey while nobody
can connect, and has a green dot while someone is connected. Its menu says who that is, disconnects them,
opens BloodDesk and turns "Share this computer" on and off. On Windows, a click on the drop opens BloodDesk,
and a right click the menu. If you do not see it there, look under the small arrow. It appears once someone
has signed in, and if a visit was running at that moment, once all visitors have left.

`blooddesk service on` and `blooddesk service off` in a terminal turn this on and off too. The terminal does
not find `blooddesk` by itself, so type the whole path: `/Applications/BloodDesk.app/Contents/MacOS/blooddesk`
on a Mac, or `BloodDesk.exe` with its folder on Windows.

**Statistics.** "Statistics" under Options puts numbers over the picture, new ones every second. In "18.0 ms,
up to 31.2 ms", the first is the middle one of that second and the other the worst. A dash means that there
was nothing to measure. Skipped frames and packet loss are a second behind, because what seems to be missing
may only be late.

| | |
|---|---|
| Picture | Its size and video format, with "HDR" while that is on. A slow connection makes it smaller |
| Frame rate | The frames that arrived, and the most there could be. A frame is only sent when something changes, so a still screen shows close to 0 fps. "Skipped" ones were replaced by a newer one before your screen could show them |
| Bitrate | What the picture takes now, and how much the other computer would use at most right now. A busy picture that looks blurry while both are low means a slow connection |
| Delay | From the capture over there to the screen here. "Until decoded" means that the time on the screen is not known |
| Encoding | The part of it until the other computer had the frame ready to be sent |
| Transfer | From then until all of it was here, with what had to be sent again |
| Decoding | Until this computer had unpacked it |
| Display | Until your screen showed it |
| Round trip | To the other computer and back, for a tiny packet |
| Route | "direct", or "relayed" through a [server of your own](self-hosting.md#the-relay) |
| Tailscale | In place of the route during a visit over [Tailscale](#tailscale): "direct", "through a peer relay", which is another computer in the tailnet, or "relayed" through a server of Tailscale, with the short name of its region. It can start relayed and become direct later |
| Network queue | How much longer packets take now than at best. It grows when the connection is full |
| Packet loss | How many of the packets that the other computer sent never arrived. BloodDesk asks for missing parts of the picture again |
| Received | Everything that arrives, with sound, and how much that was since the visit began |
| Sound | The format, how much waits to be played, and how often it ran out since these numbers came up. PCM is uncompressed. "Silent" while nothing plays |

Encoding, Transfer and the second number of the bitrate need a version on the other computer that knows about
them.

**Sound.** You hear the tab in front and every visit in a window of its own, all at once. Of several computers
in one view, you hear the one you clicked last.

"Sound" under Options turns it on or off, and the slider next to it sets how loud it is, 80% to begin with.
BloodDesk remembers both for each computer, and neither changes anything over there. Turning sound on or off
also counts for computers you have not chosen it for yet.

If two computers visit each other, only one of them can be heard at a time. Otherwise both would hear
themselves.

Sound takes about 0.3 Mbit/s, or 1.7 if one of the two computers has BloodDesk 0.9.0 or older.

**Full screen** goes on and off with Control-Command-F on macOS and Ctrl+Alt+Enter on Windows, at home as well
as during a visit. A button near the top right corner leaves it too. Over a remote screen it goes away after a
moment, and comes back when you move the mouse into that corner.

### Actions

Click the lightning bolt next to Options to have the other computer do something that is hard or impossible
with the mouse and the keyboard. It lists only what that computer can do right now. All but "Refresh picture"
take the Control permission, and a version on both computers that knows about actions.

| | Windows | Mac |
|---|---|---|
| Ctrl+Alt+Del | with "Administrator prompts" on | |
| Lock screen | yes | yes |
| Type clipboard | yes | with Accessibility allowed there |
| Block input | with "Administrator prompts" on | |
| Refresh picture | yes | yes |
| Restart… | yes | macOS asks there the first time |

- **Ctrl+Alt+Del.** You can also press the keys themselves, if your own computer passes them on. Windows does
  not. The action is missing where a policy of that computer (Software Secure Attention Sequence) keeps
  services from it, and when the visit is to a session of Windows' own Remote Desktop.
- **Type clipboard** types the text you copied, up to 4 KB, for places where pasting does not work, such as a
  sign-in screen. It changes nothing on the clipboard over there and does not need its permission. **Check
  first what you copied and where the cursor is:** a line break presses Enter, and a tab goes to the next
  field. To stop it, click or press a key in the picture. A click by someone at that computer does not stop
  it.
- **Block input** keeps the mouse and the keyboard of that computer from doing anything, so that nobody there
  gets in the way of yours. The button turns red and says "Input blocked". Click it again to end that. It also
  ends with the visit, when Control or "Administrator prompts" is switched off there, and when someone there
  presses Ctrl+Alt+Del.
- **Refresh picture** has the whole picture sent again, in case something in it looks wrong. It changes
  nothing on the other computer.
- **Restart…** asks you once more. **On Windows, work that was not saved over there is lost.** On a Mac, a
  program with unsaved work can stop the restart. The first time, macOS asks at the Mac whether BloodDesk may
  control "loginwindow". Someone has to allow that there within a minute, while the visit goes on.

After a restart BloodDesk tries for five minutes to connect again, and may ask for the password if you have
not [saved it](#passwords-and-permissions). Nobody has to be at the other computer for that if all of this is
true:

- It is a Windows computer with "Share in the background" on.
- You visit it by name or address. A visit with a code always needs a new one.
- Its owner has set their own password, or you need none there.

### Files

**To the other computer.** Drag files or folders onto the picture, or copy and paste them.

- **Drag** them from your computer over the picture and let go where they should land, such as in a folder or
  on the desktop. Folders open while you hold files over them, as usual. If you leave the picture with them,
  nothing happens. If other windows cover part of BloodDesk, it comes to the front.
- **Copy** them on your computer, then paste them into a folder in the picture, with the menu or with Ctrl+V
  or Command-V. If you have switched off "Swap ⌘ and Control" or "Swap Control and Windows key" under Options,
  use the keys of the other computer.

**From the other computer.** Copy files or folders in the picture, and paste them into a folder or onto the
desktop of your own computer. They cannot be dragged out of the picture.

**What has to be allowed.** The computer that is visited has to allow "File transfer", which is off at first.
Both computers need a version that knows about files. **Whoever has File transfer, Control and Clipboard
together can take every file that the person who shares the computer can open.** Only allow that to people you
trust with it.

What else it takes:

| To do this | The owner allows, besides File transfer |
|---|---|
| Drag files to a place in the picture | Control |
| Paste files into a folder in the picture | Control and Clipboard |
| Paste files from there on your computer | Clipboard |
| Send files that someone there accepts | nothing else |

If you have switched off Clipboard for yourself under Options, you cannot paste files either way, but you can
still drag them. On Windows, no files can be sent before someone has signed in, nor in a visit that began
then, until all visitors have left once.

**During a transfer.**

- **How it goes.** A card on the screen says what is coming from whom, how much of it is there and how long
  the rest takes. What you send you also see in your title bar. What you take has a card on both screens, so
  the people there see it as well. Several cards are a stack: move the mouse over it to see all.
- **Where the cards are.** At the bottom of the screen, in the middle, unless you choose another place under
  "Transfer pop-ups" in Settings. The card that asks whether [a visitor with a code](#over-the-internet) may
  come in is there, too.
- **Who can paste.** If you copy files and then click or press a key in the picture, the other computer can ask
  for these files for ten seconds, whatever the click was for. Yours cannot tell what it did there. If the
  connection drops in that time, it gets ten seconds again once the visit is back. **So only copy files while
  you visit computers that may have them**, or switch off Clipboard under Options first.
  - The other way, you and the programs on your computer can take files that are copied over there during your
    visit, also by the people there, but nothing that was copied before it. A card over there shows it each
    time.
- **What is pasted** is what was copied last, on either computer. If both copy files at the same moment, those
  of the visitor count. Files that you copied stay on your clipboard until you click or press a key in the
  picture.
  - Each computer learns that files were copied on the other one, but not which, until they are pasted. Until
    then an empty file stands in for them. If something else is copied before the first file has begun to
    arrive, nothing comes, and BloodDesk says so.
- **Where to paste.** Anywhere that Explorer or Finder pastes files. In other programs, such as a mail, the
  menu only pastes the empty file. Ctrl+V or Command-V in the picture asks the people over there instead where
  to save the files. On your own computer, paste into a folder or onto the desktop.
- **When the people there are asked.** Without Control you cannot put files anywhere yourself. They are asked
  instead, and can decline, choose a folder or save to Downloads. They have two minutes. The same happens
  where a program lets nothing be dropped on it, and for Ctrl+V or Command-V without the Clipboard permission.
  After two refusals in a row you have to wait before they are asked again, longer each time, up to a minute.
- **Only open files from people you trust.** The question says how many programs BloodDesk found among
  the files, also within folders, but it does not know every kind. BloodDesk marks what arrives as a download
  where the system lets it, so that the system can warn you before it opens it.
- **Cancel** on either card stops a transfer, and so does the cross in the visitor's title bar. BloodDesk
  removes what has arrived by then. Files that someone has changed in the meantime stay, and so do those that
  Explorer has already finished after a drop on Windows.
- **A bad connection** only pauses it. It waits as long as [the visit does](#passwords-and-permissions), and
  then goes on where it was. Both can cancel while it waits. Files that you were still dragging have to be
  dragged again.
- **Changed files** end it. If a file is saved while it is being sent, it would arrive part old and part new,
  so BloodDesk stops. Send it again. What is saved after BloodDesk has read the file does not arrive.
- **Names.** If a name is taken, the new file gets a number, and nothing is replaced. Only when files are
  dropped into a folder on Windows, Explorer may ask over there whether to replace what is there already.
  - Characters that the other system does not take, such as `?` on Windows, become `_`. Names that Windows
    keeps for itself, such as `con`, get one in front. Very long names are cut. Invisible characters that
    could disguise a file are left out.
  - Of several files that go to a Mac, the card says how many will be hidden there, as their names start with
    a dot. On Windows, if a path within a folder is too long to be dragged, 260 characters or more, the people
    there are asked where to save it.
- **On a Mac**, the system may ask once whether BloodDesk may use the desktop, Documents, Downloads or another
  disk. The file waits for the answer.

Up to 10,000 files and folders go at once, in folders up to 64 levels deep. With very long names it can be
fewer. Links within a folder are left out, and so are dates and notes about who may read a file.

### Terminal

A terminal lets you run commands on the other computer. Click "Terminal" in the title bar, and it opens below
the picture. While several computers share the view, the button is on the bar over each picture. If there is
none, the owner has not allowed it: "Terminal" is a permission of its own, needs no Control, and is off at
first. Both computers need a version that knows about terminals.

Think before you allow it on your computer: **whoever has a terminal can do whatever you could do there, such
as read and delete your files, without anything of it on your screen.** Only give it to people you trust with
that, and do not turn it on for everyone new while others get in without a password.

It runs the shell of whoever shares the computer: the one they use on a Mac, or zsh if none is set, and
Windows PowerShell on Windows. Every visitor can have up to eight, which nobody at that computer sees.

On Windows, a terminal only has the rights of an administrator if BloodDesk itself was started as
administrator, and not because "Administrator prompts" or "Share in the background" is on. Before anyone has
signed in there is no terminal, nor in a visit that began then, until all visitors have left once.

- **Tabs.** The plus opens another one. Pull a tab sideways to move it. Its name is what the program in it
  calls itself.
- **Windows of their own.** Pull a tab out of the strip and let go to give that terminal a window. To make it
  a tab again, press "Attach" in its title bar or drop the window on the strip. If there is no strip, hold it
  at the bottom of the picture and one comes up. Closing the window ends the terminal. Up to seven terminals
  can have a window at a time, from all visits together. In full screen the tabs stay in the strip.
- **Size.** Pull the edge between the picture and the terminals up or down.
- **Hiding.** "Terminal" in the title bar or under Options hides them and shows them again. What runs in them
  goes on. The cross on a tab ends that terminal, along with what runs in it. So does `exit` at the prompt.
- **Keyboard.** Click into the terminal or into the picture to choose which of the two gets the keys. In the
  terminal, Command-T opens another one and Command-W ends the one in front. On Windows those are Ctrl+Shift+T
  and Ctrl+Shift+W. Ctrl+Tab goes to the next one on both, and with Shift to the one before.
- **Copy, paste and find** are Command-C, V and F on a Mac, and Ctrl+Shift+C, V and F on Windows. They use the
  clipboard of the computer in front of you, so they need no permission. Pasting several lines asks first. You
  can paste up to 1 MB at once.
  - On Windows, Ctrl+V and Shift+Insert paste too. Ctrl+C and Ctrl+Insert copy if something is selected. With
    nothing selected, Ctrl+C goes to the program, which usually stops it. The right mouse button copies what
    is selected, or pastes. Where a program uses the mouse itself, hold Shift for that.
  - Programs over there do not get Ctrl+V from a Windows computer. In Vim, use Ctrl+Q instead.
  - A program over there can only put something on your clipboard by itself while the clipboard is shared.
- **Links** open in the browser on your own computer, but only those to websites.
- **More keys.** A program that fills the whole terminal, such as an editor, gets the keys for scrolling
  itself, but for the ones with Command.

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

Terminals end with the visit, and at once when the owner takes the permission back. You then see "Terminal
disabled". What is there can still be read, scrolled and copied, but what you type goes nowhere. If only the
[connection drops](#passwords-and-permissions), they go on, and show what you missed once the visit is back.

You can also start BloodDesk from a terminal on **your own** computer. `blooddesk connect CODE` visits over
the internet, like typing the code on Home, and `blooddesk --help` lists the rest, such as sharing without a
window. Type the whole path for it: `/Applications/BloodDesk.app/Contents/MacOS/blooddesk` on a Mac, or
`BloodDesk.exe` with its folder on Windows.

## Limits

- **Network.** A visit by name or address needs IPv4, normally on UDP port 47800. [Visits with a
  code](#over-the-internet) can also use IPv6, and use other UDP ports.
- **Firewall on Windows.** Windows may ask about BloodDesk at its first start. If Home says that Windows
  Firewall is blocking BloodDesk, others cannot find or reach that computer. Click "Allow" there. An
  administrator has to agree. It lets BloodDesk receive UDP on ports 47800 and 47801 on private and company
  (domain) networks, and switches off rules that block BloodDesk, also those for public networks. On a
  computer that a company manages, ask there first.
  - If Home says that Windows hides this computer on public networks, "Settings" opens the network settings of
    Windows. Only make a network private if you trust it.
- **After a restart.** Without "Share in the background", nobody can visit until someone has signed in and
  started BloodDesk. On a Mac someone always has to sign in first.
- **Administrator prompts on Windows.** Until "Administrator prompts" is on, a visitor can normally not answer
  the prompt that turns it on. Someone has to do that at the computer. Ctrl+Alt+Del, which some companies ask
  for at sign-in, needs it too.
- **Permissions for one visitor** are a convenience, not a lock. BloodDesk knows visitors by their settings,
  so after deleting those they count as new. Keep someone out with the password. To keep a monitor private,
  switch it off for everyone new, and check the visitors you have decided about before.
- **Shortcuts** that your own system keeps for itself, such as Command-Tab, do not reach the other computer.
- **Video.** Both computers need a video format in common: AV1, HEVC or H.264. Some versions of Windows need
  the HEVC or AV1 Video Extension from the Microsoft Store to show those two, and get H.264 without them.
  Versions that do not know H.264 yet need AV1 or HEVC on both computers.
- **Clipboard.** It carries text up to 4 MB, and pictures up to 16 MB as PNG and 40 megapixels. When something
  copied is both, such as cells of a table, usually only the text goes along. Versions up to 0.6.2 only
  exchange text. [Files](#files) have limits of their own.
- **Encryption.** Desktop traffic and the proof of the password are encrypted, with the cryptography of AWS-LC
  and Argon2. How BloodDesk uses them and the way codes work **have not been independently audited**.
