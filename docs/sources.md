# Sources — how Relay NX lists what a server offers

Relay NX keeps a list of sources. A source is one HTTP(S) server, named by a
URL, read through an **adapter**: a small, documented rule for turning that
server's listing into packages the app can fetch. Nothing about a source is
special-cased in the app, so the DBI site and a folder on your own machine are
the same kind of thing.

Add a source in **Sources → Add a source URL…**. The address is stored in
`sdmc:/switch/relaynx/config.json`, and its shape is in
[Configuration](#configuration) below.

## Adapters

The adapter is picked per source: `auto` (the default) tries `index-json`
first and falls back to `html-links`.

### `index-json` — a catalog file

The app asks for `<url>/catalog.json` (or the URL itself when it ends in
`.json`). Any static file server can host it:

```json
{
  "name": "My shelf",
  "items": [
    {
      "title": "Something to install",
      "url": "files/something.nsp",
      "size": 4294967296,
      "version": "1.2.0"
    }
  ]
}
```

- `url` is relative to `catalog.json`, or absolute.
- `title` is what the list shows. `name` is accepted too.
- `size` and `version` are optional; the list falls back to the file name.
- A bare array of items, without the wrapping object, works as well.

Only entries whose file name ends in a package extension are listed, unless an
item has an explicit `title`, in which case it is always listed.

### `html-links` — a folder listing, or the data behind one

The app fetches the URL and keeps every package it can see in the answer:

- every `href` that names a package file, and
- every quoted string that names one, which is how a page that draws its list
  with script carries its data (an inline JSON payload, a `\/`-escaped URL in
  a Next.js page, a plain-text index).

If nothing is found, the request is made again under the name `Switch-DBI`,
because a backend written for one installer often only answers that installer.
The listing then says so: `2 packages · html-links (asked as Switch-DBI)`.
A source can fix the name itself: `"user_agent": "Switch-DBI"`.

When a page still yields nothing, the whole answer is written to
`sdmc:/switch/relaynx/logs/last-page.txt` with its status, content type and
length, and the app quotes the first of those in the message. This is what `python3 -m http.server`, nginx `autoindex on`, Caddy's
`file_server browse`, Apache's `IndexOptions FancyIndexing`, and most NAS
"share links" already serve — no configuration on the server side.

```
$ python3 -m http.server 8080 --directory /srv/switch
Serving HTTP on 0.0.0.0 port 8080 ...
```

Then add `http://192.168.1.20:8080/` as a source. Relay NX lists every `.nsp`,
`.xci`, `.nsz`, `.xcz` and `.nro` on that page. Relative links, `%20` escapes
and `&amp;` entities are resolved against the page's URL.

### A server that wants a token

A source can carry headers, which every request to it sends. A backend that
answers `401` is asking for this:

```json
{ "name": "DBI", "url": "https://dbi.ultranx.ru", "adapter": "auto",
  "headers": ["Authorization: Bearer <your token>"] }
```

The app says so in the listing when a server answers 401 or 403, rather than
reporting an empty page.

### `auto`

`index-json`, then `html-links`. The default, and the right choice unless a
server is slow enough that the double request matters.

## Package extensions

`nsp`, `xci`, `nsz`, `xcz`, `nca`, `nro`.

## Fetching

Chosen packages are downloaded to the **packages folder** (`Sources →
Packages folder`, default `sdmc:/switch/relaynx/packages`) with a progress
dialog that shows bytes, the total when the server sends it, and a percentage.
A transfer that stalls below 1 KB/s for 30 seconds is failed rather than left
hanging. A failed or cancelled transfer leaves nothing behind.

HTTPS is used for any source whose URL starts with `https://`. On the console
libcurl comes from devkitPro's `switch-curl` (mbedTLS). When the app ships a
certificate bundle at `romfs:/cacert.pem` it is used; without one, certificate
verification is off, which is why a source you rely on should be plain HTTP on
your own network, where that is the normal case anyway.

## Configuration

`sdmc:/switch/relaynx/config.json`, written by the app:

```json
{
  "download_dir": "sdmc:/switch/relaynx/packages",
  "dbi_path": "sdmc:/switch/DBI.nro",
  "dbi_pass_path": false,
  "sources": [
    { "name": "DBI", "url": "https://dbi.ultranx.ru", "adapter": "auto" },
    { "name": "192.168.1.20:8080", "url": "http://192.168.1.20:8080/", "adapter": "html-links" }
  ]
}
```

A missing or broken file is replaced by these defaults rather than stopping the
app; a source the user removes stays removed until it is added again.

## Install from a link

**Install → Install from a link…** takes one address and works out what to do
with it:

- a package (`.nsp`, `.xci`, `.nsz`, `.xcz`, `.nro`) is fetched straight into
  the packages folder;
- anything else is read as a listing, and the files on it are shown to pick
  from — the same adapters as a configured source, so a link to a DBI page, a
  NAS share or `python3 -m http.server` all work. Add a scheme-less address and
  Relay NX assumes `https://`.

That is the same move DBI makes when you give it a URL, up to the point where
the package has to be written into the console's content storage.

## DBI's own repo links

An address like `https://dbi.ultranx.ru/link/<user>/<pass>` is a **DBI repo
link**, not a listing: a request to it answers a page saying to get a pairing
code, because the catalog belongs to a session that DBI itself establishes
(its HTTP server browser, `https://dbi.ultranx.ru/pair/<code>`). Relay NX says
so in the listing rather than reporting an empty page.

What it can do instead is mirror DBI's own server list: **Sources → Reload
DBI's servers** reads `sdmc:/switch/DBI/dbi.locations` — written when DBI pairs
a console — and adds every server in it as a source.

![DBI's servers imported](img/dbi-servers.png)

## What happens after a download

Relay NX does not install NCAs itself. That needs the console's keys, AES-CTR
decryption of each NCA and a ticket import through the ES service, which libnx
4.x does not expose; a half-working installer writing to the NAND is worse than
none. DBI is closed source — no plugin API, no IPC, no exported entry point —
so the only interface that exists is the loader's next-load environment, the
same one hbmenu uses to start anything at all.

**Open DBI** writes the path of `dbi.nro` with `envSetNextLoad()` and quits;
hbmenu starts DBI, which finds the packages Relay NX fetched in the packages
folder. Relay NX finds `dbi.nro` itself — `/switch/DBI.nro`, `/switch/dbi.nro`,
`/switch/DBI/…`, or hbmenu's own `/switch/apps/DBI/` folder — so there is no
path to type. **Sources → Installer** overrides it when yours lives somewhere
else.

**Sources → Start DBI with the package** passes the selected `.nsp` as the next
app's argument, for a build of DBI that takes the file that way. Off by
default: a build that ignores it simply opens its menu.

Installs above roughly 4 GB need **title mode**: hbmenu's `Title Override`
before starting, or a forwarder. In applet mode the content manager's heap caps
an install far below a retail game.
