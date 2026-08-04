# Gibson Visualizer — Sender/Receiver (JUCE, VST3/AU)

Visualisation 3D du mix inspirée de *The Art of Mixing* (David Gibson). Analyse pure, audio 100 % pass-through.

- **X** = panoramique, **Y** = fréquence (log, graves en bas), **Z** = amplitude (fort = proche).
- 1 blob 3D par piste, jusqu'à 64 Senders, rendu OpenGL 60 fps.

## Pourquoi la mémoire partagée (et pas OSC/WebSockets) ?

| Critère | Shared memory (mmap) | OSC/UDP | WebSockets |
|---|---|---|---|
| Latence | ~0 (lecture directe RAM) | ms + jitter | ms + handshake |
| CPU par Sender | quasi nul | sérialisation + socket | pire |
| 50 instances | trivial | 50 sockets | 50 connexions |
| Fiabilité | pas de perte | paquets perdus | reconnexions |

Implémentation (`common/GibsonShared.h`) :

1. **Fichier mappé** (`juce::MemoryMappedFile` sur `TMP/GibsonVisualizer.shm`) : fonctionne aussi entre processus séparés (plugins sandboxés/bridgés).
2. **64 slots fixes** — chaque Sender réclame un slot par CAS atomique sur `ownerId` ; un heartbeat (`lastWriteMs`) permet de récupérer les slots de plugins morts (crash, fermeture brutale du DAW).
3. **Seqlock par slot** : le writer n'est jamais bloqué, le reader recommence sa copie si une écriture était en cours. Zéro mutex, zéro allocation, zéro syscall en régime permanent.

## Budget CPU du Sender

- `processBlock` : pass-through + quelques multiplications-accumulations (RMS/peak/pan/corrélation) + push dans un `AbstractFifo` lock-free. **Aucune FFT sur le thread audio.**
- FFT 2048 pts + mapping en 96 bandes log + publication IPC : `juce::Timer` à **30 Hz sur le thread message**. ≈ négligeable même ×50.

## Structure

```
common/GibsonShared.h        IPC : layout mémoire, TrackWriter (Sender), MixReader (Receiver)
sender/SenderProcessor.*     Analyse (FFT, RMS, pan, corrélation) + publication
sender/SenderEditor.h        GUI minimale : nom + couleur
receiver/ReceiverProcessor.h Pass-through pur + état de visibilité des pistes
receiver/ReceiverEditor.*    Rendu OpenGL (blobs, grille, caméra orbitale) + panneau pistes
CMakeLists.txt               2 cibles VST3/AU, JUCE 8 via FetchContent
```

## Compilation

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

Prérequis : CMake ≥ 3.22, compilateur C++17, (Linux : paquets dev X11/ALSA/GL habituels de JUCE).

## Utilisation

1. **Gibson Sender** sur chaque piste → nommer + choisir une couleur.
2. **Gibson Receiver** sur le Master (dernier de la chaîne ou piste de monitoring).
3. Souris : **glisser** = orbite, **molette** = zoom. Panneau de droite : afficher/masquer chaque piste.

## Notes / limites connues

- Blobs semi-transparents non triés par profondeur (artefacts d'alpha mineurs possibles) ; passer `alpha = 1.0` dans `renderOpenGL()` si gênant.
- Le Receiver rebuild chaque mesh (≈ 2 000 sommets) par frame : ~100 k sommets à 50 pistes, négligeable pour un GPU moderne. Optimisation possible : déformation dans le vertex shader via une texture 1D de spectre.
- Au-delà de 64 Senders, les instances supplémentaires restent en pass-through silencieux (pas de slot).
