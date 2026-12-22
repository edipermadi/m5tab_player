#!/bin/sh
# make_test_files.sh DIR: the files test_core expects (needs ffmpeg)
set -e
d=${1:?directory}; mkdir -p "$d"
f="ffmpeg -hide_banner -loglevel error -y"
S="aevalsrc=0.5*sin(2*PI*440*t)|0.5*sin(2*PI*880*t):s=48000:d=10"
M="aevalsrc=0.5*sin(2*PI*440*t):s=48000:d=10"
$f -f lavfi -i "$S" -ar 44100 -c:a libmp3lame -b:a 192k -metadata title=Constant -metadata artist=Tester "$d/cbr.mp3"
$f -f lavfi -i "$S" -ar 44100 -c:a libmp3lame -q:a 2 -metadata title="Variável Мир" "$d/vbr.mp3"
$f -f lavfi -i "$S" -c:a libmp3lame -b:a 128k -write_xing 0 -id3v2_version 0 -map_metadata -1 "$d/noxing.mp3"
$f -f lavfi -i "$M" -ar 22050 -c:a libmp3lame -b:a 64k -id3v2_version 4 -metadata title=Mono "$d/mono22.mp3"
$f -f lavfi -i "$S" -c:a libopus -b:a 128k -metadata title="Opus Test" -metadata artist=Tester "$d/stereo.opus"
$f -f lavfi -i "$M" -c:a libopus -b:a 48k -metadata title="Opus Mono" "$d/mono.opus"
echo "this is not music" > "$d/not-audio.mp3"
