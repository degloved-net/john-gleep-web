const embeddedParts = new Map();

function embedPart(file, done, total) {
    const chunks = document.querySelectorAll('.embedded');
    const blobs = [];
    for (const chunk of chunks) {
        const binary = atob(chunk.textContent);
        const bytes = new Uint8Array(binary.length);
        for (let i = 0; i < binary.length; i++) {
            bytes[i] = binary.charCodeAt(i);
        }
        blobs.push(bytes);
        chunk.remove();
    }
    embeddedParts.set(file, new Blob(blobs));
    document.currentScript.remove();

    const progress = document.getElementById('status-progress');
    document.getElementById('status').style.visibility = 'visible';
    progress.style.display = 'block';
    progress.max = total * 2;
    progress.value = done;
}
