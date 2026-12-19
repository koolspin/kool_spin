# GiantSteps Tempo

The nightly BPM gate's dataset (`specs/bpm-evaluation/spec.md`, ADR 0004 §9): 664 two-minute previews of electronic dance music, from Beatport.

- **`annotations.tsv`:** for each track, its name, its tempo, and its MP3's MD5, separated by tabs, sorted by name. `import.sh` writes it from the dataset's repository, <https://github.com/GiantSteps/giantsteps-tempo-dataset>, at commit `d51ab2422e76abacfaa86616a57054bc222ec9fd`. Three tracks have no tempo (0.0), and aren't scored.
- **`download.sh <folder>`:** downloads the audio, which isn't in this repository, and checks each file's MD5.

## The tempos and their licence

The tempos are the second annotations of the dataset, from a crowdsourced experiment:

> Hendrik Schreiber and Meinard Müller. "A Crowdsourced Experiment for Tempo Estimation of Electronic Dance Music." Proceedings of the 19th International Society for Music Information Retrieval Conference (ISMIR), Paris, France, 2018.

They're published under the Creative Commons Attribution 4.0 International licence (CC BY 4.0), on Zenodo (<https://zenodo.org/records/3553625>), and in the dataset's repository as `annotations_v2/`. `annotations.tsv` copies them unchanged, with the MD5s from the repository's `md5/`.

The dataset itself:

> Peter Knees, Ángel Faraldo, Perfecto Herrera, Richard Vogl, Sebastian Böck, Florian Hörschläger, and Mickael Le Goff. "Two Data Sets for Tempo Estimation and Key Detection in Electronic Dance Music Annotated from User Corrections." Proceedings of the 16th International Society for Music Information Retrieval Conference (ISMIR), Málaga, Spain, 2015.

## The audio

Beatport's preview links (`http://geo-samples.beatport.com/lofi/<name>.mp3`) have answered 404 since at least 2026-12-18. The dataset's own download script now fetches each file from a copy at JKU (`https://www.cp.jku.at/datasets/giantsteps/backup/<name>.mp3`) first, and `download.sh` does the same. The audio belongs to its owners; it's downloaded for evaluation only, and never committed.
