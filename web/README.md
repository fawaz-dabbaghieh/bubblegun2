# BubbleGun2 in the browser

A web page that finds the bubbles of a genome graph (`.gfa` or `.gfa.gz`), shows how many there are, how large and how nested, and downloads any of them as a small GFA with the pieces of the `P` and `W` lines that run through them. BubbleGun2 runs in the page itself as WebAssembly. Nothing is uploaded: the built page even forbids itself to contact another server.

## Run it

Needs Node.js 20 or newer, CMake and [Emscripten](https://github.com/emscripten-core/emsdk) (tested with 7.0.5).

```bash
cd web
npm install
source /path/to/emsdk/emsdk_env.sh
npm run wasm       # compiles ../src and wasm/ to src/wasm/bubblegun.{js,wasm}
npm run dev        # opens a development server
npm run build      # makes the final page in dist/
npm run preview    # serves dist/
```

Run `npm run wasm` again after any change in `../src` or `wasm/`.

## Test it

```bash
npm test
npx playwright install chromium-headless-shell   # once
npm run e2e
```

`npm test` covers reading and cutting, and compares cuts with a simple second version on random graphs. To compare the bubbles with the command-line tool too:

```bash
BUBBLEGUN_CLI=$PWD/../build/bubblegun_cpp BUBBLEGUN_GRAPHS=/path/to/graphs npm test
```

## What it finds

All types of [docs/definitions.md](../docs/definitions.md), as `bubblegun_cpp bchains --cyclic` does.

Positions are on the first sample of the header's `RS` tag, else on CHM13, GRCh38, or the sample of the first path.

## How it works

- `wasm/gfa_index` reads the file in pieces and keeps the nodes, links and lengths, but no sequences and no paths. For every 16 kb of the file it notes the lowest and highest node there, and for paths the position.
- `wasm/bubble_cut` cuts bubbles out. Only the parts of the file whose node range fits are read again. Of the two end nodes, only the side facing the bubble counts, so links and steps outside the bubble are left out.
- A path that passes a bubble twice gives two pieces. `W` pieces get their own start and end; `P` pieces are named `path:start-end`, as gfaidx does (0-based, end excluded).
- A `.gz` file cannot be read from the middle, so each download unpacks it again. Plain files are faster.
- `src/worker.ts` runs all this beside the page. `src/components` is the page.

The GFA from `gfaidx index_gfa` can be opened, but has no paths: gfaidx keeps them in its `.pdx` file.

## Size limits

A page gets at most 4 GB of memory, which is enough for about 20 million nodes. Paths need next to none. Larger graphs end with a message.

| Graph | File | Nodes | Time | Memory (whole tab) |
|---|---|---|---|---|
| HPRC v1.1 chrY (Minigraph-Cactus) | 77 MB | 0.16 M | 0.8 s | 0.3 GB |
| HPRC v1.1 chr22 (Minigraph-Cactus) | 1.0 GB | 2.8 M | 7 s | 0.9 GB |
| HPRC v2 chr1 (PGGB, no paths) | 0.5 GB gzip | 11.7 M | 19 s | 3.0 GB |

From Chromium on an ARM machine.

## Show a new type of bubble

Add it to `src/bubbleTypes.ts`, at its place in the `BubbleType` enum of `../src/bubbles/bubbles.h`. The charts, filter, table and downloads use that list.

## Put it online

The page is a folder of static files with relative links, so any web server works. For GitHub Pages, set *Settings > Pages > Source* to "GitHub Actions" and add a workflow that

1. checks out the repository,
2. installs Emscripten (`mymindstorm/setup-emsdk`) and Node.js (`actions/setup-node`),
3. runs `npm ci`, `npm run wasm` and `npm run build` in `web/`,
4. uploads `web/dist` with `actions/upload-pages-artifact` and publishes it with `actions/deploy-pages`.

gfaidx-viz has such a workflow in `.github/workflows/deploy-pages.yml`. Nothing is deployed from here yet.
