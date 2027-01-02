import {existsSync, readFileSync, writeFileSync} from 'node:fs';
import {extname} from 'node:path';

const [page, title, color, background, art, logo] = process.argv.slice(2);
if (!background) {
    console.error('usage: loading-screen.mjs INDEX.html TITLE BAR_COLOR BACKGROUND_COLOR [ART.jpg] [LOGO.png]');
    process.exit(1);
}
const escape = text => text.replace(/[&<>"]/g, c => `&#${c.charCodeAt(0)};`);
const TYPES = {'.jpg': 'image/jpeg', '.png': 'image/png', '.webp': 'image/webp'};
const image = (id, path) => path && existsSync(path) ? `<img id="${id}" src="data:${TYPES[extname(path)]};base64,${readFileSync(path, 'base64')}" alt="">` : '';

const style = `<style>
#status { display: block; background: ${background}; color: #fff; transition: opacity .6s; }
#status.done { opacity: 0; pointer-events: none; }
#status-splash, #status-progress, #status-notice { display: none !important; }
#art { width: 100%; height: 100%; object-fit: cover; }
#loading { position: absolute; inset: auto 0 0; padding: 10vh 5vw 5vh; background: linear-gradient(transparent, ${background}e6 55%, ${background});
    font: 600 clamp(14px, 1.4vw, 24px) system-ui, sans-serif; font-variant-numeric: tabular-nums; text-shadow: 0 1px 4px #000; }
#logo { display: block; width: clamp(200px, 30vw, 560px); margin-bottom: 2vh; }
#progress { display: flex; flex-wrap: wrap; gap: .2em 1em; justify-content: space-between; align-items: baseline; }
#details { font-weight: 500; opacity: .85; }
#bar { margin-top: .55em; height: 6px; background: #ffffff30; overflow: hidden; }
#bar div { height: 100%; width: 0; background: ${color}; transition: width .18s; }
#loading.failed #details, #loading.failed #bar { display: none; }
#bar.pending div { width: 25%; transition: none; animation: pending 1.5s ease-in-out infinite; }
@keyframes pending { from { transform: translateX(-100%); } to { transform: translateX(400%); } }
@media (prefers-reduced-motion: reduce) { #bar.pending div { animation: none; } }
</style>
`;
const markup = `${image('art', art)}
            <div id="loading">
                ${image('logo', logo)}
                <div id="progress"><span id="label" role="status">Loading ${escape(title)}…</span><span id="details"></span></div>
                <div id="bar" class="pending"><div></div></div>
            </div>
            `;

function watch() {
    const get = id => document.getElementById(id), started = performance.now(), samples = [];
    const timer = setInterval(update, 250), screen = get('status');
    new MutationObserver((changes, observer) => {
        if (screen.isConnected) return;
        observer.disconnect();
        document.body.append(screen);
        screen.getBoundingClientRect();
        screen.classList.add('done');
        setTimeout(() => screen.remove(), 700);
    }).observe(document.body, {childList: true});

    function update() {
        const source = get('status-progress');
        if (!source || screen.classList.contains('done')) {
            clearInterval(timer);
            return;
        }
        const problem = [...get('status-notice').childNodes].map(node => node.textContent).join(' ').trim();
        if (problem) {
            clearInterval(timer);
            get('loading').classList.add('failed');
            get('label').textContent = `The game could not start: ${problem.replace(/[.\s]*$/, '')}. Reload the page to try again.`;
            return;
        }
        const now = performance.now(), known = source.hasAttribute('value') && source.max > 1;
        const loaded = known ? source.value : 0, total = known ? source.max : 0, done = known && loaded >= total;
        const local = typeof embeddedParts !== 'undefined' || typeof embeddedFiles !== 'undefined';
        samples.push([now, loaded]);
        while (samples.length > 1 && samples[1][0] < now - 3000) samples.shift();
        const speed = (loaded - samples[0][1]) / Math.max(500, now - samples[0][0]) / 1000;
        const elapsed = Math.floor((now - started) / 1000), details = [];
        if (loaded && !done && !local) {
            details.push(`${(loaded / 1e6).toFixed(1)} of ${(total / 1e6).toFixed(1)} MB`);
            if (speed > 0) details.push(`${speed.toFixed(1)} MB/s`);
        }
        details.push(`${Math.floor(elapsed / 60)}:${String(elapsed % 60).padStart(2, '0')} elapsed`);
        const text = done ? 'Starting the game' : loaded ? local ? 'Reading game files' : 'Downloading game files' : get('label').textContent;
        if (get('label').textContent !== text) get('label').textContent = text;
        get('details').textContent = details.join('  ·  ');
        get('bar').classList.toggle('pending', done || !loaded);
        get('bar').firstElementChild.style.width = done || !loaded ? '' : `${100 * loaded / total}%`;
    }
}

let html = readFileSync(page, 'utf8');
for (const [anchor, text] of [
    ['</head>', `${style}</head>`],
    ['<progress id="status-progress">', `${markup}<progress id="status-progress">`],
    ['<script src="index.js"></script>', `<script>\n(${watch})();\n</script>\n\t\t<script src="index.js"></script>`],
]) {
    if (html.split(anchor).length !== 2) throw Error(`${page} is not godot 4's default page: ${anchor}`);
    html = html.replace(anchor, () => text);
}
writeFileSync(page, html);
