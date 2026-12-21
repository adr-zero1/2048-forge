# 2048 Forge

Un jeu 2048 en C avec SDL2 : les tuiles partent de l'acier froid et chauffent à chaque fusion, jusqu'à 2048,
chauffée à blanc. On joue seul, contre la machine, ou on regarde un réseau de neurones apprendre à jouer.

![Une tuile 2048](docs/partie.jpg)

![Menu](docs/menu.jpg)

![Joueur contre machine](docs/duel.jpg)

![Entraînement de l'agent](docs/agent.jpg)

## Modes

| Mode | Principe |
|---|---|
| Player | le 2048 classique |
| Machine | l'ordinateur joue tout seul |
| Player vs machine | deux plateaux, la machine joue après chacun de vos coups |
| RL agent | un réseau de neurones s'entraîne, et ses parties sont rejouées en direct |

L'interface du jeu est en anglais.

## Installation

| | macOS | Linux | Windows |
|---|---|---|---|
| État | testé (puce Apple) | non testé | non testé |

### macOS

Avec [Homebrew](https://brew.sh) :

```sh
xcode-select --install
brew install sdl2 sdl2_ttf sdl2_mixer
git clone https://github.com/adr-zero1/2048-forge.git
cd 2048-forge
make run
```

### Linux (Ubuntu, Debian)

```sh
sudo apt install build-essential git libsdl2-dev libsdl2-ttf-dev libsdl2-mixer-dev
git clone https://github.com/adr-zero1/2048-forge.git
cd 2048-forge
make run
```

### Windows

Avec [MSYS2](https://www.msys2.org), dans le terminal « UCRT64 » :

```sh
pacman -S git make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2 \
  mingw-w64-ucrt-x86_64-SDL2_ttf mingw-w64-ucrt-x86_64-SDL2_mixer
git clone https://github.com/adr-zero1/2048-forge.git
cd 2048-forge
make CC=gcc
./2048.exe
```

### Musique

Les effets sonores sont fabriqués par le jeu. Pour ajouter une musique de fond, placer un fichier MP3 ici :
`assets/music/background.mp3`.

## Commandes

| Touche | Action |
|---|---|
| Flèches | déplacer les tuiles, choisir dans les menus |
| `Entrée` | valider |
| `R` | nouvelle partie |
| `S` | sauvegarder |
| `L` | charger la dernière sauvegarde |
| `Échap` | sauvegarder et revenir, ou quitter depuis le menu |

Les menus fonctionnent aussi à la souris. Les réglages permettent de changer la vitesse de la machine, les
volumes et le tremblement de l'écran.

## L'agent

L'entraînement demande Python 3.11 ou plus récent. Depuis le dossier du projet, sur macOS et Linux :

```sh
python3 -m venv venv
venv/bin/pip install -r requirements.txt
```

Sur Windows :

```powershell
python -m venv venv
venv\Scripts\pip install -r requirements.txt
```

Ensuite, dans le jeu : Play, RL agent, puis Start training. L'agent est sauvegardé à chaque arrêt et
reprend où il en était. On peut aussi l'entraîner sans le jeu :

```sh
venv/bin/python rl.py
```

| Option | Effet |
|---|---|
| `--fresh` | repartir de zéro |
| `--minutes 10` | s'arrêter après 10 minutes |
| `--device cpu` | choisir `cpu`, `mps` ou `cuda` |

### Méthode

Un coup se fait en deux temps : le joueur glisse les tuiles, puis une nouvelle tuile apparaît au hasard. Le
réseau apprend la valeur V du plateau entre les deux, c'est-à-dire les points encore à gagner :

```
Q(plateau, coup) = points de la fusion + V(plateau après le coup)
```

C'est du Q-learning profond : 512 parties sont jouées en même temps, et l'agent joue toujours le coup de plus
grande valeur. Le réseau est convolutif et regarde les tuiles voisines par paires, dans les deux directions.

### Résultats

Mesurés sur 512 parties complètes, après un entraînement sur un MacBook avec puce M2 :

| Entraînement | 2 minutes | 7 min 38 s |
|---|---|---|
| Score moyen | 7 485 | 11 365 |
| Meilleur score | 24 728 | 32 528 |
| Atteignent 512 | 74 % | 80 % |
| Atteignent 1024 | 29 % | 53 % |
| Atteignent 2048 | 1 % | 13 % |

## Organisation du code

- `main.c` : règles, animations, sons, interface et sauvegardes
- `rl.py` : le réseau et son entraînement
- `assets/` : police [Roboto](https://github.com/googlefonts/roboto-classic)

Le jeu et `rl.py` sont deux programmes séparés : l'agent écrit sa progression et sa dernière partie dans deux
petits fichiers texte, que le jeu relit.

## Origine

Ce projet est parti d'un [2048 en C](https://github.com/DawdBe/2048-game) réalisé en groupe avec DawdBe,
ZEBOUCHIlinaa et AmEnA3. L'interface, les effets et l'agent ont été refaits pour cette version.
