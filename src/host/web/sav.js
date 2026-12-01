/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * SAVE: is a FatFs volume in the ROM's .sav, which a page with the db
 * setting keeps as its sectors (osal/emscripten/sav.c): in RAM while the
 * machine runs, and in the IndexedDB database db names, one record a
 * sector, keyed by its number. One database holds the one volume of the one
 * ROM it is named for. A sector that is not there reads as zeros, and those
 * the volume frees are deleted. The machine starts only once page.js has
 * read the database whole into map and set db, under a lock that keeps
 * other players off it. Each write goes to it once the script that made it
 * is done, in one transaction, and a sync waits until what it wrote is
 * stored (kept). Once a transaction fails, lost is set and every write and
 * sync after it fails, so the program hears of it. A page without db keeps
 * no saves, and its machine never reaches these.
 *
 * --pre-js puts this file at the top of the factory, before page.js, which
 * makes the store in the machine's worker, and a test of the backing makes
 * its own.
 */

const SAV_SECTOR = 512, SAV_SECTORS = 131072;

function savSectors() {
    return {
        map: new Map(), top: 0, db: null,
        dirty: new Set(), queued: false, writing: null, frozen: false, lost: false,
        // A sav_kept_t: 0 kept, 1 still being stored, 2 lost.
        kept() {
            return this.lost ? 2 : this.dirty.size || this.writing ? 1 : 0;
        },
        read(off, at, len) {
            for (let n = 0; n < len;) {
                const lba = Math.floor((off + n) / SAV_SECTOR), in_ = (off + n) % SAV_SECTOR;
                const k = Math.min(SAV_SECTOR - in_, len - n);
                const sec = this.map.get(lba);
                if (sec)
                    HEAPU8.set(sec.subarray(in_, in_ + k), at + n);
                else
                    HEAPU8.fill(0, at + n, at + n + k);
                n += k;
            }
        },
        write(off, at, len) {
            if (this.lost)
                return 0;
            for (let n = 0; n < len;) {
                const lba = Math.floor((off + n) / SAV_SECTOR), in_ = (off + n) % SAV_SECTOR;
                const k = Math.min(SAV_SECTOR - in_, len - n);
                let sec = this.map.get(lba);
                if (!sec)
                    this.map.set(lba, sec = new Uint8Array(SAV_SECTOR));
                sec.set(HEAPU8.subarray(at + n, at + n + k), in_);
                this.dirty.add(lba);
                this.top = Math.max(this.top, lba + 1);
                n += k;
            }
            this.queue();
            return 1;
        },
        // The count sectors from first read as zeros again.
        drop(first, count) {
            for (const lba of [...this.map.keys()])
                if (lba >= first && lba - first < count) {
                    this.map.delete(lba);
                    this.dirty.add(lba);
                }
            this.queue();
        },
        // The volume ends at sector n.
        truncate(n) {
            this.drop(n, SAV_SECTORS);
            this.top = Math.min(this.top, n);
            while (this.top && !this.map.has(this.top - 1))
                this.top--;
        },
        queue() {
            if (this.queued)
                return;
            this.queued = true;
            queueMicrotask(() => this.flush());
        },
        // One transaction of what changed, after the one before it. A quit
        // before the database is read has nothing to store.
        flush() {
            this.queued = false;
            if (!this.db || this.frozen || !this.dirty.size)
                return this.writing;
            const keys = [...this.dirty];
            this.dirty.clear();
            const before = this.writing || Promise.resolve();
            const done = before.then(() => new Promise((resolve) => {
                const tx = this.db.transaction('sectors', 'readwrite');
                const os = tx.objectStore('sectors');
                for (const k of keys) {
                    const sec = this.map.get(k);
                    if (sec)
                        os.put(sec.slice(), k);
                    else
                        os.delete(k);
                }
                tx.oncomplete = () => resolve();
                tx.onabort = tx.onerror = () => {
                    this.lost = true;
                    resolve();
                };
            }));
            const settled = done.then(() => {
                if (this.writing === settled)
                    this.writing = null;
            });
            return this.writing = settled;
        },
        // The .sav as a file: every sector up to the last one held, and
        // none before the program first writes to SAVE:, which the page
        // then gives as the empty volume.
        file() {
            const out = new Uint8Array(this.top * SAV_SECTOR);
            for (const [k, sec] of this.map)
                out.set(sec, k * SAV_SECTOR);
            return out.buffer;
        },
    };
}
