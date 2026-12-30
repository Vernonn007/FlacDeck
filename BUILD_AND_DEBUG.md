# FlacDeck - build and debug guide (WSL Ubuntu + HEN)

If you build in WSL without Docker, work in the Linux home folder (`~`), NOT under `/mnt/c`. Windows drives break
file permissions and line endings.

## 1. Get a working toolchain
Option A - Docker (works from Windows PowerShell). One time only:
    git clone https://github.com/ps3dev/ps3dev-docker
    cd ps3dev-docker
    docker build -t ps3dev-docker .
Every session, from the folder that holds this file:
    docker run -it --rm -v "${PWD}:/src" -w /src ps3dev-docker bash
Inside that container PS3DEV and PSL1GHT are already set. The Docker route may
be run from a normal Windows folder.

Option B - ps3toolchain by hand:
    sudo apt update
    sudo apt install -y autoconf automake bison flex gcc libelf-dev make \
      texinfo libncurses5-dev patch python-is-python3 python3 subversion wget \
      zlib1g-dev libtool libtool-bin libgmp3-dev pkg-config git bzip2 xz-utils
    git clone https://github.com/ps3dev/ps3toolchain && cd ps3toolchain && ./toolchain.sh
    # then add to ~/.bashrc and re-open the shell:
    export PS3DEV=/usr/local/ps3dev
    export PSL1GHT=$PS3DEV
    export PATH=$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin
The build can take an hour and fail partway. If it does, use Option A.

Check it worked (all four must print something):
    echo $PS3DEV $PSL1GHT
    which powerpc64-ps3-elf-gcc make_self_npdrm sfo.py pkg.py
(Some installs name the tools `sfo` and `pkg` without .py; that is fine.)

## 2. Test the toolchain on its own first (5 minutes, saves hours)
    cd $PSL1GHT/samples/audio/audiotest      # or: find / -name audiotest -path "*samples*"
    make pkg
Copy the resulting .pkg to the PS3, install, launch.
- Sample launches: toolchain and HEN are fine, go to step 3.
- Sample also gives 80029530: the problem is the toolchain/signing or HEN,
  not FlacDeck. Fix that first (see "If even the sample fails" below).

## 3. Build FlacDeck
    cd ~/flacdeck
    make clean
    make pkg
Expected result: `flacdeck.pkg` next to the Makefile, no errors. Then check:
    ls -l build/pkg build/pkg/USRDIR
    file build/pkg/USRDIR/EBOOT.BIN
You should see PARAM.SFO, ICON0.PNG, and USRDIR/EBOOT.BIN (a few MB). If
EBOOT.BIN is missing or 0 bytes, the signing step failed silently:
    make_self_npdrm flacdeck.elf /tmp/test.bin UP0001-FLAC00001_00-0000000000000000
and read the error it prints.

Check the package settings:
    cat build/pkg/PARAM.SFO | strings | head -30
It should include FLAC00001, FlacDeck and 01.8000.

## 4. Install and run on the PS3
1. Delete any earlier FlacDeck: XMB > Game > FlacDeck > Triangle > Delete.
2. Copy `flacdeck.pkg` to the PS3 (USB root, or FTP to /dev_hdd0/packages).
3. XMB > Game > Install Package Files > Standard > flacdeck.pkg.
4. Launch it. Put FLACs in /dev_hdd0/music or a USB folder named Music.

## 5. If it fails to launch (80029530 etc.)
Work down this list, one change at a time:
1. Rebuild from clean and re-install after deleting the old copy.
2. Use another title ID. A stale install can confuse the PS3. In the Makefile
   change APPID to FLAC00002, make clean, make pkg, install.
3. Check the PS3 free space on /dev_hdd0 (the installed app is a few MB).
4. Launch the sample from step 2 again to confirm HEN is still happy
   (re-enable HEN after every cold boot).
5. Try the non-NPDRM route: in the Makefile pkg rule, replace the
   `$(SELF_NPDRM) ... $(CONTENTID)` line with
       @$(FSELF) $(OUTPUT).elf $(BUILD)/pkg/USRDIR/EBOOT.BIN
   rebuild, reinstall. (Some HEN versions prefer one signing type.)
6. Strip the app down to find what breaks it: temporarily replace `main()` in
   source/main.c with just `int main(void){return 0;}` and build. If even that
   gives 80029530 it is the packaging/toolchain; if it launches, add code back.

## 6. If it launches but misbehaves
Startup, drive scans, cover loading and frame timing go to `flacdeck.log`,
rewritten on every launch in each of these places that can be written:
    /dev_hdd0/game/FLAC00001/USRDIR/flacdeck.log
    /dev_hdd0/tmp/flacdeck.log
    /dev_usb000/flacdeck.log
Lines to look for:
    frames sent by: RSX        good; "CPU (slower)" means the RSX copy test failed
    1920x1080: 59.9 fps, ...   measured speed and CPU time per frame
    scan /dev_usb000: N tracks which drives were found
If 1080p takes too long for 10 seconds in a row (loading does not count), the app
first draws fewer wave lines, then none, and only then drops to 720p.
`video=1080` in config.txt forbids the drop. `video=720` in config.txt forces that from the start.
Over FTP from Windows (multiMAN open on the PS3):
    curl.exe "ftp://<PS3 IP>/dev_hdd0/game/FLAC00001/USRDIR/flacdeck.log"

Other symptoms:
- Black screen, no music: check `/dev_hdd0/music` contains .flac files.
- Sound in the wrong speakers: channel order assumption, see
  `map_frame()` in source/player.c.
- No lyrics from the internet: see the lines starting with "lyrics for" in the
  log. `http 200` or `404` means the site answered; `net 1` to `3` is the
  network, name lookup or connection; `net 5` is a wrong date on the console.
- No surround: set PS3 Settings > Sound > Audio Output (HDMI LPCM 5.1/7.1 or
  Optical Dolby Digital 5.1), then press SELECT in the app
  and change Sound output.

## If even the sample fails (step 2)
- Re-enable HEN and retry, since it does not survive a reboot.
- Make sure the PS3 firmware is supported by your HEN version.
- Rebuild the toolchain via Docker (Option A). A broken manual toolchain is
  the most common cause.
- Ask on the PSL1GHT / PS3Xploit communities with the exact error and your
  firmware and HEN version.
