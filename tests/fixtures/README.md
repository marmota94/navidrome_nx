stream-tone.mp3 is an original synthetic 440 Hz sine wave for decoder tests,
generated locally with:

    ffmpeg -f lavfi -i sine=frequency=440:duration=3 -ar 44100 -ac 2 -c:a libmp3lame -b:a 192k -write_xing 0 stream-tone.mp3

It contains no third-party recording.
