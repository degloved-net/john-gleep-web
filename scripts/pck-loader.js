const packBlockSize = 262144;
const packBlockLimit = 96;

function readBlob(blob, bytes) {
    const url = URL.createObjectURL(new Blob(['-', blob]));
    const request = new XMLHttpRequest();
    request.open('GET', url, false);
    request.overrideMimeType('text/plain; charset=x-user-defined');
    request.send();
    URL.revokeObjectURL(url);

    const text = request.responseText;
    if (text.length !== bytes.length + 1) {
        throw new Error('could not read the game files');
    }
    for (let i = 0; i < bytes.length; i++) {
        bytes[i] = text.charCodeAt(i + 1);
    }
}

function createPack(size, partSize, parts) {
    const blocks = new Map();

    function readParts(position, bytes) {
        let done = 0;
        while (done < bytes.length) {
            const part = Math.floor((position + done) / partSize);
            const start = position + done - part * partSize;
            const end = Math.min(start + bytes.length - done, partSize);
            readBlob(parts[part].slice(start, end), bytes.subarray(done, done + end - start));
            done += end - start;
        }
    }

    function getBlock(index) {
        let bytes = blocks.get(index);
        if (bytes) {
            blocks.delete(index);
        } else {
            const start = index * packBlockSize;
            bytes = new Uint8Array(Math.min(packBlockSize, size - start));
            readParts(start, bytes);
            if (blocks.size >= packBlockLimit) {
                blocks.delete(blocks.keys().next().value);
            }
        }
        blocks.set(index, bytes);
        return bytes;
    }

    return {
        size,
        read(buffer, offset, length, position) {
            const end = Math.min(position + length, size);
            if (end - position >= packBlockSize) {
                readParts(position, buffer.subarray(offset, offset + end - position));
                return end - position;
            }
            let current = position;
            while (current < end) {
                const index = Math.floor(current / packBlockSize);
                const start = current - index * packBlockSize;
                const bytes = getBlock(index).subarray(start, start + end - current);
                buffer.set(bytes, offset + current - position);
                current += bytes.length;
            }
            return Math.max(0, end - position);
        },
    };
}

function mountPack(node, pack) {
    node.usedBytes = pack.size;
    node.stream_ops = {
        llseek: node.stream_ops.llseek,
        read: (stream, buffer, offset, length, position) => pack.read(buffer, offset, length, position),
    };
}

function unzipPart(body, part, report) {
    const count = new TransformStream({
        transform(chunk, controller) {
            report(chunk.byteLength);
            controller.enqueue(chunk);
        },
    });
    return new Response(body.pipeThrough(count).pipeThrough(new DecompressionStream('gzip')), {
        headers: { 'content-type': 'application/octet-stream', 'content-length': part.size },
    });
}

async function downloadPart(part, cache, report) {
    const key = `${part.file}?${part.hash}`;
    for (let attempt = 1; ; attempt++) {
        let loaded = 0;
        try {
            let response = cache && await cache.match(key);
            if (response) {
                const blob = await response.blob();
                if (blob.size === part.size) {
                    report(part.zipped);
                    return blob;
                }
                await cache.delete(key);
            }

            const download = await fetch(part.file, { cache: 'no-store' });
            if (!download.ok) {
                throw new Error(`${part.file}: http ${download.status}`);
            }
            response = unzipPart(download.body, part, (bytes) => {
                loaded += bytes;
                report(bytes);
            });
            if (cache) {
                try {
                    await cache.put(key, response);
                } catch (error) {
                    cache = null;
                    throw error;
                }
                response = await cache.match(key);
            }
            const blob = await response.blob();
            if (blob.size !== part.size) {
                throw new Error(`${part.file}: incomplete download`);
            }
            return blob;
        } catch (error) {
            report(-loaded);
            if (attempt === 4) {
                throw error;
            }
            await new Promise(resolve => setTimeout(resolve, 1000 * attempt));
        }
    }
}

async function openCache(manifest) {
    const cache = await globalThis.caches?.open(manifest.name).catch(() => null);
    if (cache) {
        const keep = new Set(Object.values(manifest.files).flatMap(file =>
            file.parts.map(part => new URL(`${part.file}?${part.hash}`, location.href).href)));
        for (const request of await cache.keys()) {
            if (!keep.has(request.url)) {
                await cache.delete(request);
            }
        }
    }
    return cache;
}

async function loadParts(parts, load) {
    const blobs = new Map();
    let next = 0;
    async function work() {
        while (next < parts.length) {
            const part = parts[next++];
            blobs.set(part, await load(part));
        }
    }
    await Promise.all([work(), work(), work(), work()]);
    return blobs;
}

function loadSplitPck(engine, manifest) {
    const preload = engine.preloadFile;
    const start = engine.startGame;
    const allParts = Object.values(manifest.files).flatMap(file => file.parts);
    const total = allParts.reduce((sum, part) => sum + part.zipped, 0);
    const embedded = typeof embeddedParts === 'undefined' ? null : embeddedParts;
    let loaded = embedded ? total : 0;
    let files;

    function report(bytes) {
        const progress = document.getElementById('status-progress');
        loaded += bytes;
        if (progress) {
            progress.max = embedded ? total * 2 : total;
            progress.value = loaded;
        }
    }

    async function loadFiles() {
        if (typeof DecompressionStream === 'undefined') {
            throw new Error('update your browser to play');
        }
        const cache = embedded ? null : await openCache(manifest);
        return loadParts(allParts, embedded
            ? part => {
                const blob = embedded.get(part.file);
                embedded.delete(part.file);
                return unzipPart(blob.stream(), part, report).blob();
            }
            : part => downloadPart(part, cache, report));
    }

    async function getFile(name) {
        const blobs = await files;
        const file = manifest.files[name];
        if (!file) {
            throw new Error(`missing file: ${name}`);
        }
        return { size: file.size, partSize: file.partSize, blobs: file.parts.map(part => blobs.get(part)) };
    }

    globalThis.loadGameFile = async function (url) {
        const name = url.split('/').pop();
        const { blobs } = await getFile(name);
        const type = name.endsWith('.wasm') ? 'application/wasm' : 'application/octet-stream';
        return new Response(new Blob(blobs), { headers: { 'content-type': type } });
    };

    engine.startGame = function (options) {
        files = loadFiles();
        return start.call(this, { ...options, onProgress: null });
    };

    engine.preloadFile = async function (file, path) {
        if (file !== 'index.pck') {
            return preload.call(this, file, path);
        }
        const { size, partSize, blobs } = await getFile(file);
        const buffer = new ArrayBuffer(1);
        buffer.pack = createPack(size, partSize, blobs);
        return preload.call(this, buffer, path || file);
    };
}
