#!/usr/bin/env python3
"""Render original X51 illustrated guides: macOS say, Pillow, ffmpeg. No music.
Run from any folder: python3 Site/vidz/render_tutorials.py
Temporary renders stay outside the repo; published outputs go to public/.
Source snapshot: c33ab8be182332c97515fd1f3a704023c9aeb5b0.
"""
from pathlib import Path
import html
import json
import math
import subprocess
import tempfile
import textwrap
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
PUBLIC = HERE / 'public'
REVISION = 'c33ab8be182332c97515fd1f3a704023c9aeb5b0'
SOURCE = 'https://github.com/AgentiLoop/Mach5/blob/' + REVISION + '/'
GUIDES = [
    {
        'slug': 'what-is-x51', 'title': 'What is X51?', 'tag': '01 / START HERE',
        'description': 'Meet the operating system, its virtual computer, and the desktop you can explore.',
        'scenes': [
            ('A computer. An operating system.', ['Mach5 = the virtual computer', 'X51 = its Unix-style operating system'],
             'Mach five is a virtual computer with its own board design. X fifty one is the Unix-style operating system written for it. They are two parts of the same project: the machine, and the system running inside it.', 'README.md#L5-L9'),
            ('Two ways to run on a Mac', ['PowerPC 750: emulated processor', 'Arm64: Apple silicon virtualization', 'Choose in the Processor menu'],
             'On an Apple silicon Mac, Mach five can emulate a Power P C seven fifty, or run the Arm sixty four version using Apple virtualization. The Processor menu switches between them. Both use the same desktop volume.', 'README.md#L35-L48'),
            ('A desktop with its own habits', ['Windows snap and move together', 'Tear-off menus stay within reach', 'Files, Editor, Terminal and Settings'],
             'The desktop has windows that snap together and move as a group. Menus can tear off and stay where you put them. Start with Files, Editor, Terminal, and Settings to explore the system.', 'README.md#L13-L15'),
            ('More than a desktop', ['Kernel + C library + shell', 'Strata file system and layers', 'Window server + Toolkit + apps'],
             'Under the desktop are a kernel, a C library, a shell, and the Strata file system. Strata layers keep earlier volume states. A window server and toolkit give applications their windows, menus, and controls.', 'README.md#L195-L204'),
            ('Your first small project', ['On Arm64, open Terminal', 'Copy examples into /Home', 'Compile hello.c with cc'],
             'On Arm sixty four, you can try the included C compiler. Copy the examples into Home, then compile hello dot C. Keep your own work in Home, because a new build replaces System. The installation guide shows how to get started.', 'README.md#L50-L69'),
        ]
    },
    {
        'slug': 'install-x51-mac', 'title': 'Install X51 on a Mac', 'tag': '02 / BUILD & RUN',
        'description': 'An illustrated source-build walkthrough for Apple silicon Macs, with requirements and disk-care notes.',
        'scenes': [
            ('Before you begin', ['Apple silicon Mac', 'Swift 6 + LLVM 18 with lld', 'App declares macOS 27.0 minimum'],
             'This is an illustrated source-build guide, not a recording of an installation. You need an Apple silicon Mac, Swift six, and L L V M eighteen with L L D. This source snapshot declares mac O S twenty seven as the app minimum. Check your system before starting.', 'build.sh#L62-L80'),
            ('1. Get the source', ['In macOS Terminal:', 'git clone https://github.com/AgentiLoop/Mach5.git', 'cd Mach5'],
             'In the Mac Terminal, clone the Mach five repository from AgentiLoop on GitHub, then change into the Mach five folder. These commands run on the Mac, not inside X fifty one. Keep this project folder in its final location.', 'build.sh#L76-L80'),
            ('2. Prepare the tools', ['swift --version', 'With Homebrew already installed:', 'brew install llvm@18'],
             'Check that your Swift toolchain reports version six or later. With Homebrew already installed, install L L V M eighteen using the command shown. The project requires its linker, L L D, as well as the compiler.', 'README.md#L19-L28'),
            ('3. Build the system', ['./build.sh', 'Builds the emulator and both processors', 'Creates boot ROMs and system volumes'],
             'From the repository folder, run dot slash build dot sh. This builds the emulator, boot ROMs, and X fifty one system volumes for both processors. Wait for it to finish successfully. If it fails, read the first error before trying to launch the app.', 'build.sh#L1-L16'),
            ('4. Open the desktop', ['open .build/Mach5.app', 'Let the boot console reach the desktop', 'Processor menu: PowerPC or Arm64'],
             'Open dot build slash Mach five dot app. Let the boot console reach the desktop. To try Arm sixty four, choose it in the Processor menu. Use this signed app, because the virtual machine needs its Hypervisor entitlement.', 'README.md#L23-L44'),
            ('5. Protect your work', ['Desktop disk: X51/Build/Desktop.img', 'Keep your files in /Home', 'Keep the repository folder in place'],
             'Your desktop disk is Desktop dot image under X fifty one slash Build. Keep your own files in Home. New builds replace System, Apps, and dev. For a backup, shut down the app before copying the desktop disk. Keep the repository in place, because the app embeds its paths.', 'README.md#L31-L37'),
            ('6. Try a first program', ['In X51 Terminal, with Arm64 selected:', 'cp /System/Examples/* /Home; cd /Home', 'cc hello.c && ./hello'],
             'With Arm sixty four selected, open Terminal inside X fifty one. Copy the examples into Home, change into Home, then compile and run hello dot C with the commands shown. This compiler is available on Arm sixty four, not on the Power P C version.', 'README.md#L50-L69'),
        ]
    },
    {
        'slug': 'x51-origins', 'title': 'How X51 got started', 'tag': '03 / THE ORIGINS',
        'description': 'The documented path from BeigeBox processor code to a new machine, file system, and desktop.',
        'scenes': [
            ('The documented starting point', ['BeigeBox supplied the PowerPC core', 'Interpreter, MMU, FPU and compiler', 'Mach5 uses its own board design'],
             'The documented story starts with BeigeBox. Mach five inherited its Power P C interpreter, memory management, floating point unit, and Power P C to Arm sixty four compiler. The Macintosh hardware that BeigeBox emulates was not carried over.', 'README.md#L5-L9'),
            ('December 22, 2026', ['First recorded Mach5 commit', 'PowerPC 750 on an original board', 'Repository history, not a conception date'],
             'The repository history begins on December twenty second, twenty twenty six. Its first recorded commit describes a Power P C seven fifty from BeigeBox on an original board. That tells us when this recorded history begins, not when the idea was first conceived.', 'commit:94264b9'),
            ('Storage, then a working system', ['Strata: checksums and layers', 'X51: boot ROM, kernel and C library', 'Shell and commands boot from Strata'],
             'The next early commits add Strata, a copy on write file system with checksums and layers, then X fifty one itself: a boot ROM, kernel, C library, shell, and commands that boot from Strata. These are all recorded on the same date.', 'commit:998d4c8,fde5d04'),
            ('From console to desktop', ['Display, keyboard, mouse and typeface', 'Window server, toolkit and apps', 'Tear-off menus, dock, Files and Editor'],
             'The early history then adds display, keyboard, mouse, and a typeface. A window server, toolkit, and apps follow, with joining windows, tear off menus, a dock, Files, Editor, and Settings. The commit sequence shows the desktop taking shape.', 'commit:256ed76,71aafef,31d46bb,ffd270a,669da8a,e4e7d1f'),
            ('Follow the project from here', ['Read the README and commit history', 'Separate documented facts from guesses', 'Next: build and explore X51 yourself'],
             'The project documentation now describes both Power P C and Arm sixty four versions. For the fuller story, read the repository and its commit history. This guide sticks to that record, without inventing a founder motivation. Next, use the installation guide to explore it yourself.', 'README.md#L35-L48'),
        ]
    },
]


def run(*args):
    subprocess.run([str(a) for a in args], check=True)


def font(size, bold=False):
    return ImageFont.truetype('/System/Library/Fonts/Supplemental/Arial' + (' Bold' if bold else '') + '.ttf', size)


def lines(draw, text, face, width):
    result = []
    row = ''
    for word in text.split():
        test = (row + ' ' + word).strip()
        if draw.textlength(test, font=face) > width and row:
            result.append(row)
            row = word
        else:
            row = test
    if row:
        result.append(row)
    return result


def slide(guide, scene, index):
    title, bullets, narration, source = scene
    image = Image.new('RGB', (960, 540), '#101923')
    draw = ImageDraw.Draw(image)
    draw.rectangle((0, 0, 959, 8), fill='#80dbd1')
    draw.text((40, 26), 'VIDZ  /  X51', font=font(22, True), fill='#80dbd1')
    draw.text((490, 30), guide['tag'] + '  /  ' + str(index + 1), font=font(17), fill='#abc1d2')
    draw.text((40, 76), title, font=font(37, True), fill='#f3f7fa')
    assert draw.textlength(title, font=font(37, True)) < 890, title
    draw.rounded_rectangle((40, 141, 920, 361), radius=16, fill='#1b2d3d', outline='#355469')
    y = 166
    for bullet in bullets:
        wrapped = lines(draw, bullet, font(25), 790)
        for number, row in enumerate(wrapped):
            draw.text((64 if number == 0 else 88, y), ('•  ' if number == 0 else '') + row, font=font(25), fill='#e4eef5')
            y += 32
        y += 12
    assert y < 367, (title, y)
    caption_lines = lines(draw, narration, font(21), 880)
    assert len(caption_lines) <= 5, (title, caption_lines)
    for line_index, row in enumerate(caption_lines):
        draw.text((40, 381 + line_index * 25), row, font=font(21), fill='#f3f7fa')
    draw.text((40, 516), 'Illustrated guide • synthetic narration • no music', font=font(13), fill='#a4b6c6')
    draw.rectangle((0, 535, int(960 * (index + 1) / len(guide['scenes'])), 539), fill='#80dbd1')
    return image


def stamp(seconds):
    millis = round(seconds * 1000)
    hours, millis = divmod(millis, 3600000)
    minutes, millis = divmod(millis, 60000)
    seconds, millis = divmod(millis, 1000)
    return f'{hours:02}:{minutes:02}:{seconds:02}.{millis:03}'


def source_links(reference):
    if reference.startswith('commit:'):
        return ' · '.join('<a href="https://github.com/AgentiLoop/Mach5/commit/' + commit + '">' + commit + '</a>' for commit in reference[7:].split(','))
    return '<a href="' + SOURCE + reference + '">' + html.escape(reference) + '</a>'


def watch_page(guide, duration):
    slug = guide['slug']
    title = html.escape(guide['title'])
    transcript = []
    for heading, bullets, narration, source in guide['scenes']:
        transcript.append('<h3>' + html.escape(heading) + '</h3><p>' + html.escape(narration) + '</p><ul>' + ''.join('<li><code>' + html.escape(b) + '</code></li>' for b in bullets) + '</ul><p class="quiet">Source: ' + source_links(source) + '</p>')
    return '''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>''' + title + ''' — Vidz</title><style>
*{box-sizing:border-box}body{margin:0;background:#101923;color:#f3f7fa;font:17px/1.65 system-ui,sans-serif}main{max-width:1000px;margin:auto;padding:24px}a{color:#80dbd1}h1{line-height:1.15}video{width:100%;background:#000;height:auto}button{background:#80dbd1;color:#101923;font:inherit;border:0;border-radius:6px;padding:10px 18px;margin:12px 8px 10px 0;cursor:pointer}.quiet{color:#abc1d2;font-size:14px}section{border-top:1px solid #355469;margin-top:24px;padding-top:12px}code{white-space:pre-wrap;overflow-wrap:anywhere}a:focus-visible,button:focus-visible{outline:3px solid white;outline-offset:3px}#status{min-height:1.7em}
</style></head><body><main><nav><a href="/">Vidz / all guides</a> · <a href="/#youtube-test">YouTube test (not working in StrataSphere)</a> · <a href="https://x51.xcf.ai">X51 home</a></nav>
<h1>''' + title + '''</h1><p>''' + html.escape(guide['description']) + '''</p>
<video id="video" width="960" height="540" controls playsinline preload="metadata" poster="/media/''' + slug + '''.jpg" src="/media/''' + slug + '''.mp4"><track kind="captions" src="/media/''' + slug + '''.vtt" srclang="en" label="English">Use the direct MP4 link below.</video>
<div><button id="play" type="button">Play</button><button id="pause" type="button">Pause</button><button id="restart" type="button">Restart</button></div><p id="status" role="status">Ready. Press Play.</p>
<p class="quiet">''' + str(round(duration)) + ''' seconds · 960 × 540 · H.264 / AAC · synthetic English narration · no music</p>
<p><a href="/media/''' + slug + '''.mp4">Open MP4 directly</a> · <a href="/media/''' + slug + '''.vtt">English captions</a> · <a href="/media/''' + slug + '''.txt">Plain-text transcript</a></p>
<p class="quiet">Illustrated slides, not a recording of a live installation. Narration is also printed in the video. Sources are pinned to repository snapshot ''' + REVISION[:7] + '''; requirements may change. Playback inside X51 has not been verified.</p>
<section><h2>Transcript, steps & sources</h2>''' + ''.join(transcript) + '''</section>
<footer>Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.<br><a href="/">Back to all guides</a></footer></main>
<script>
(function(){var v=document.getElementById('video'),s=document.getElementById('status');
function play(){try{var p=v.play();if(p&&p.catch)p.catch(function(e){s.textContent='Could not play: '+e.message;});}catch(e){s.textContent='Could not play: '+e.message;}}
document.getElementById('play').onclick=play;document.getElementById('pause').onclick=function(){v.pause();};document.getElementById('restart').onclick=function(){v.currentTime=0;play();};
v.addEventListener('timeupdate',function(){s.textContent=(v.paused?'Paused':'Playing')+' — '+v.currentTime.toFixed(1)+' / '+(isFinite(v.duration)?v.duration.toFixed(1):'?')+' seconds';});v.addEventListener('ended',function(){s.textContent='Finished. Press Restart to watch again.';});v.addEventListener('error',function(){s.textContent='Playback error '+(v.error?v.error.code:'unknown')+'. Try the direct MP4 link.';});
}());
</script></body></html>'''


def main():
    media = PUBLIC / 'media'
    media.mkdir(parents=True, exist_ok=True)
    manifest = []
    with tempfile.TemporaryDirectory(prefix='x51-guides-') as temporary:
        work = Path(temporary)
        for guide in GUIDES:
            slug = guide['slug']
            segments = []
            captions = ['WEBVTT', '']
            transcript = [guide['title'], '', 'Illustrated guide; synthetic narration; no music.', 'Sources pinned to ' + REVISION, '']
            elapsed = 0.0
            for index, scene in enumerate(guide['scenes']):
                stem = work / (slug + '-' + str(index))
                png, audio, clip = (stem.with_suffix(suffix) for suffix in ('.png', '.aiff', '.mp4'))
                picture = slide(guide, scene, index)
                picture.save(png)
                if index == 0:
                    picture.save(media / (slug + '.jpg'), quality=90)
                run('/usr/bin/say', '-v', 'Samantha', '-r', '155', '-o', audio, scene[2])
                speech = float(subprocess.check_output(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'default=nw=1:nk=1', str(audio)]))
                duration = math.ceil((speech + 0.8) * 24) / 24
                run('ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-loop', '1', '-framerate', '24', '-i', png, '-i', audio, '-t', str(duration), '-vf', 'format=yuv420p', '-c:v', 'libx264', '-profile:v', 'baseline', '-level', '3.1', '-preset', 'fast', '-tune', 'stillimage', '-crf', '22', '-r', '24', '-c:a', 'aac', '-b:a', '96k', '-ar', '48000', '-ac', '1', '-af', 'apad', clip)
                segments.append(clip)
                captions.extend([str(index + 1), stamp(elapsed) + ' --> ' + stamp(elapsed + duration), '\n'.join(textwrap.wrap(scene[2], 76)), ''])
                transcript.extend([scene[0], scene[2], '\n'.join(scene[1]), 'Source: ' + scene[3], ''])
                elapsed += duration
            listing = work / (slug + '.list')
            listing.write_text(''.join("file '" + str(clip) + "'\n" for clip in segments))
            output = media / (slug + '.mp4')
            run('ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'concat', '-safe', '0', '-i', listing, '-c', 'copy', '-use_editlist', '0', '-movflags', '+faststart', output)
            assert output.stat().st_size < 24 * 1024 * 1024, 'Keep each guide small enough for static asset delivery'
            run('ffmpeg', '-hide_banner', '-loglevel', 'error', '-i', output, '-f', 'null', '-')
            actual = float(subprocess.check_output(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'default=nw=1:nk=1', str(output)]))
            (media / (slug + '.vtt')).write_text('\n'.join(captions))
            (media / (slug + '.txt')).write_text('\n'.join(transcript))
            (PUBLIC / (slug + '.html')).write_text(watch_page(guide, actual))
            manifest.append({'slug': slug, 'title': guide['title'], 'description': guide['description'], 'duration': round(actual, 2), 'bytes': output.stat().st_size})
            print(json.dumps(manifest[-1]), flush=True)
    (PUBLIC / 'tutorials.json').write_text(json.dumps(manifest, indent=2) + '\n')


if __name__ == '__main__':
    main()
