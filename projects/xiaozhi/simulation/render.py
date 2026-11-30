"""Capture the pinned Xiaozhi application on a host with c++, libopus-dev and Pillow.

Run: python3 render.py /path/to/xiaozhi-esp32
GPIO edges, network transport and the service reply are simulated. The board callback,
event handling, state validation, Ogg parsing and decoded PCM are executed locally.
"""
from array import array
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

here = Path(__file__).resolve().parent
source = Path(sys.argv[1]).resolve() / "main"
gallery = here.parent / "images"

def function(text, marker):
    start = text.index(marker)
    opening = text.index("{", start)
    depth = 1
    for end in range(opening + 1, len(text)):
        depth += (text[end] == "{") - (text[end] == "}")
        if not depth:
            return text[start:end + 1]
    raise ValueError(marker)

def font(size, mono=False):
    return ImageFont.truetype("DejaVuSansMono.ttf" if mono else "DejaVuSans.ttf", size)

def render(name, board, title, lines, samples=None):
    image = Image.new("RGB", (860, 540), "#10191f")
    draw = ImageDraw.Draw(image)
    draw.text((34, 24), board, font=font(22), fill="#89cbd4")
    draw.text((32, 65), title, font=font(37), fill="#eef4f5")
    draw.line((34, 133, 826, 133), fill="#51616b")
    for i, line in enumerate(lines):
        draw.text((34, 152 + i * 30), line, font=font(18, True), fill="#d6e8df")
    if samples is not None:
        middle = 418
        scale = 49 / max(1, max(abs(v) for v in samples))
        for x in range(792):
            start, end = x * len(samples) // 792, (x + 1) * len(samples) // 792
            segment = samples[start:max(start + 1, end)]
            draw.line((34+x, middle-max(segment)*scale, 34+x, middle-min(segment)*scale), fill="#6bcec2")
    draw.text((34, 494), "Host simulation  /  scripted GPIO and network  /  original Xiaozhi code", font=font(17), fill="#aab9c0")
    image.save(gallery / name)

with TemporaryDirectory() as tmp:
    work = Path(tmp)
    app = (source / "application.cc").read_text()
    (work / "application_paths.inc").write_text("\n".join(function(app, "void Application::" + n + "(") for n in
        ("HandleToggleChatEvent", "ContinueOpenAudioChannel", "SetListeningMode")))
    for board, title, source_file in (
        ("atom-echos3r", "Atom VoiceS3R", "atom_echos3r.cc"),
        ("atoms3r-echo-base", "AtomS3R + Atomic Echo Base", "atoms3r_echo_base.cc"),
    ):
        board_dir = source / "boards/m5stack" / board
        (work / "board_button.inc").write_text(function((board_dir / source_file).read_text(), "void InitializeButtons()"))
        demux = source / "audio/demuxer"
        subprocess.run(["c++", "-std=c++17", *(["-DSIM_RETRY"] if board == "atoms3r-echo-base" else []), "-I"+str(here), "-I"+str(work), "-I"+str(source),
                        "-I"+str(demux), "-I"+str(board_dir), str(here/"capture.cpp"),
                        str(source/"device_state_machine.cc"), str(demux/"ogg_demuxer.cc"), "-lopus", "-o", str(work/"capture")], check=True)
        log = subprocess.check_output([str(work/"capture"), str(source/"assets/locales/en-US/welcome.ogg")], cwd=work, text=True)
        setup, rest = log.split("[conversation]\n")
        setup = setup.split("[setup]\n")[1].strip().splitlines()
        conversation, playback = rest.split("[playback]\n")
        samples = array("h")
        samples.frombytes((work/"audio.pcm").read_bytes())
        if board == "atom-echos3r":
            render("voices3r-button.png", title, "Button and audio self-test", setup)
            render("voices3r-playback.png", title, "Listening and prompt playback", conversation.strip().splitlines()+playback.strip().splitlines(), samples)
        else:
            retry = log.split("[retry]\n")[1].split("[conversation]\n")[0]
            render("atoms3r-reconnect.png", title, "Retrying a voice connection", retry.strip().splitlines()+conversation.strip().splitlines()[:-1])
