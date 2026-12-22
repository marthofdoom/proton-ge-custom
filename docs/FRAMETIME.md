# Frame-time interface

Proton can publish when a game presents its frames, so that other programs (performance monitors, frame rate
tuners, benchmarks) can read frame rates and frame times without loading anything into the game. It works while the
game runs, with Vulkan, OpenGL, and Direct3D through DXVK, D7VK, VKD3D-Proton or wined3d. No launch options are needed.

The interface is a folder in shared memory. A reader creates it, which switches the interface on; each process that
presents then keeps one file there, a ring buffer with the times of its last 2048 presents. Without the folder
nothing is written.

A build of Proton has the interface if its `win32u.so` contains the string `PROTON_FRAMETIME_DIR`.

## Folder

`/dev/shm/proton-frametime-<uid>/`, with the numeric user ID, contains one file `<pid>` per process that presents.

* The reader creates the folder, with mode 0700 (or 0755 to let other users read). Proton ignores it if it belongs
  to another user, is a symbolic link, or is writable for the group or for others.
* Proton looks for the folder once per second when a frame is presented. Files appear with the first present after
  that, and are complete as soon as they have their name.
* When its file or the folder is removed, a process stops writing there within a second, and creates a new file if
  the folder is still there. Remove the folder to switch the interface off.
* Files of processes that have ended stay behind. Readers should delete them when `/proc/<pid>` does not exist.
* A game and its launcher are separate processes, with a file each.

`PROTON_FRAMETIME_DIR=<absolute path>` selects another folder, which the reader also has to create, for example if
Steam runs in a sandbox with its own `/dev/shm`. It should be on a tmpfs. An empty value disables the interface.

## File format, version 1

Little-endian, 69632 bytes, the same for 32-bit and 64-bit games. The file starts with the header; the bytes from
52 to `header_size` are 0.

| Offset | Size | Field           | Value |
| -----: | ---: | :-------------- | :---- |
|      0 |    8 | `magic`         | `PROTONFT` |
|      8 |    4 | `version`       | 1, only changes when the format becomes incompatible |
|     12 |    4 | `header_size`   | 4096, the offset of the first record |
|     16 |    4 | `record_size`   | 32 |
|     20 |    4 | `capacity`      | 2048, the number of records, always a power of two |
|     24 |    4 | `clock_id`      | 1 for `CLOCK_MONOTONIC` |
|     28 |    4 | `pid`           | process ID, as the game sees it |
|     32 |    8 | `start_time_ns` | time when the file was created |
|     40 |    8 | `game_id`       | `SteamGameId`, or `SteamAppId`, or 0 |
|     48 |    4 | `head`          | number of records written so far, modulo 2^32 |

Record number `i` is at `header_size + (i % capacity) * record_size`:

| Offset | Size | Field         | Value |
| -----: | ---: | :------------ | :---- |
|      0 |    8 | `time_ns`     | time when the present was called |
|      8 |    4 | `duration_ns` | time spent in the call, at most 2^32 - 1; long when it waits for vsync |
|     12 |    4 | `surface`     | the window (low 32 bits of the HWND), or 0 |
|     16 |    4 | `flags`       | bits 0-7: 1 for Vulkan (also Direct3D through it), 2 for OpenGL; bit 8: the call failed |
|     20 |   12 | reserved      | 0 |

Later versions of Proton may use reserved bytes for new fields, where 0 means that the value is not provided. Readers
should take `header_size`, `record_size` and `capacity` from the file, ignore flags they don't know, and reject files
with another `magic` or `version`.

## Reading

1. Open the file read-only and map it. Never write to it or truncate it, the latter crashes the game.
2. Read `head` (with acquire semantics) and copy the records from the last one read up to `head`.
3. Issue an acquire fence and read `head` again. Drop each record `i` with `head - i >= capacity` (modulo 2^32), it
   may have been overwritten during the copy.
4. Check once in a while that the file is still the same one (`st_ino`), and that the process is alive.

At 240 frames per second the buffer holds more than 8 seconds, so reading once per second is enough.

The frame time is the difference between the `time_ns` of successive records with the same `surface`. Records are
written when the call returns, so if several threads present, sort by `time_ns` first.

```python
#!/usr/bin/env python3
import mmap, os, struct, time

folder = os.environ.get("PROTON_FRAMETIME_DIR") or f"/dev/shm/proton-frametime-{os.getuid()}"
os.makedirs(folder, mode=0o700, exist_ok=True)      # switches the interface on
files = {}                                          # name: (inode, map, records read)
while True:
    time.sleep(1)
    for name in filter(str.isdigit, os.listdir(folder)):
        path = os.path.join(folder, name)
        if not os.path.exists(f"/proc/{name}"):     # the process has ended
            os.unlink(path)
            files.pop(name, None)
            continue
        inode = os.stat(path).st_ino
        if name not in files or files[name][0] != inode:
            with open(path, "rb") as f:
                files[name] = inode, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ), 0
        inode, data, last = files[name]
        magic, version, offset, size, capacity, clock, pid, start, game, head = struct.unpack_from("<8s6IQQI", data)
        if magic != b"PROTONFT" or version != 1:
            continue
        count = min((head - last) & 0xffffffff, capacity)
        records = [((head - n) & 0xffffffff,
                    struct.unpack_from("<QIII", data, offset + (head - n) % capacity * size))
                   for n in range(count, 0, -1)]
        now, = struct.unpack_from("<I", data, 48)
        records = [r for i, r in records if (now - i) & 0xffffffff < capacity]
        files[name] = inode, data, head
        for surface in {r[2] for r in records}:
            times = sorted(r[0] for r in records if r[2] == surface)
            if len(times) > 1:
                gaps = [b - a for a, b in zip(times, times[1:])]
                print(f"pid {name}, game {game}, window {surface:#x}: {len(gaps) * 1e9 / sum(gaps):.1f} fps,"
                      f" longest frame {max(gaps) / 1e6:.1f} ms")
```

## Limits

* The times are taken when the game's present call arrives in Wine, not when the frame is shown on the screen.
* Generated frames are counted if the game presents them itself (DLSS or FSR frame generation), but not if they are
  added below Wine (lsfg-vk, the driver, gamescope).
* Software-rendered windows (GDI, DirectDraw without D7VK) and front buffer rendering in OpenGL are not counted.
