# 🎹 TREVOR BEAT DS v1.1.2 — 민트 '트래버(ㅌ)' 칩튠 그루브박스 + CLEAN MELODY FULL SONG

커펌된 **닌텐도 DSi (TWiLight Menu++)** 와 melonDS · DeSmuME · Lemuroid 같은 에뮬레이터에서 실제로 동작하는
홈브루 **칩튠 드럼 머신 & 스텝 시퀀서**입니다. C 언어 + [libnds v2 (calico)](https://github.com/devkitPro/libnds) (`devkitARM`)로 작성했고,
`DERBY DS v1.0.1`과 `TREVOR PET DS v1.1.0`에서 **실제 화이트 DSi로 검증을 마친 플랫폼 코드**
(`powerOn(POWER_ALL_2D)` → `MODE_5_2D` → RAM 프레임버퍼 → `DC_FlushRange` → VBlank DMA → `while (pmMainLoop())`)를
그대로 유지했습니다. 하드웨어 타이머 2/3(calico 소유)은 건드리지 않습니다.

> **v1.1.2 NEW — `SONG` 클린 멜로디(Clean Melody Edition)!** 아래 화면의 `SONG` 버튼을 누르면 내 곡 **"픽셀 속 점프 대시 (Remastered)"** 를
> Spotify **Basic Pitch**가 MIDI로 옮긴 2,030개 음표에서 잔뜩 섞인 유령음·배음·안쪽 화음 잡음을 걷어 내고,
> **주 멜로디(LEAD) + 베이스(BASS) + 가끔 들리는 화성(MID)** 의 **최대 3성부 클린 멜로디 887개 음표**로 **처음부터 끝까지(02:45)**
> 훨씬 또렷하게 연주합니다. 이제 주 멜로디가 앞에 나오고, 6개 보이스 슬롯(V1..V6) 중 동시에 울리는 건 최대 3개(V4~V6는 쉼)입니다.
>
> **v1.1.1 — 실시간 60Hz 정속(real-time catch-up) 수정!** 실제 DSi에서 v1.1.0이 원곡보다 "너무 느리다"는 제보를 받고 고쳤습니다.
> 소프트웨어 렌더링이 한 프레임에 16.67ms를 넘기면 루프가 30fps·20fps로 떨어져 박자와 `SONG` 곡이 0.5×·0.33×로 느려지던 버그입니다.
> 이제 메인 루프는 calico의 64비트 틱 카운터(`tickGetCount()`, 523,655 Hz)로 **실제 경과한 VBlank 프레임(59.8261 Hz)** 을 세어,
> 렌더링이 몇 프레임 걸리든 `game_update()`·PSG 보이스·징글을 **그 횟수만큼(1~6프레임) 따라잡아** 실행하고 화면은 한 번만 그립니다.
> BPM·`02:45` 곡 시계·음 길이가 실제 시간 그대로(100%) 흐릅니다. 하드웨어 타이머 2/3은 여전히 건드리지 않고, calico가 소유한 틱 카운터를 읽기만 합니다.

| 민트 그루브 플레이 | 420 BPM GOLD TURBO! |
| --- | --- |
| ![플레이](docs/screenshots/02_mint_groove_playing.png) | ![420](docs/screenshots/06_420_turbo_gold.png) |
| **스톱 상태 (깔끔한 편집 화면)** | **`JUMP DASH` 아케이드 보너스 프리셋** |
| ![스톱](docs/screenshots/01_stopped_mint_groove.png) | ![점프대시](docs/screenshots/09_jump_dash_playing.png) |
| **`DERBY RUN` 140 BPM · 패턴 B** | **`CHIP BOSS` 160 BPM · 패턴 D** |
| ![더비](docs/screenshots/07_derby_run_playing.png) | ![보스](docs/screenshots/08_chip_boss_playing.png) |
| **BPM 42 힌트 (`TAP ME!`)** | **420 BPM!! 잠금 해제 순간** |
| ![42](docs/screenshots/04_bpm42_hint.png) | ![420잠금해제](docs/screenshots/05_420_turbo_unlocked.png) |
| **LEAD 음정 편집 (`NOTE C5`)** | **SAVED! 토스트** |
| ![편집](docs/screenshots/10_edit_lead_note.png) | ![저장](docs/screenshots/11_saved_toast.png) |
| **EMPTY 프리셋** | **패턴 라이브 전환 (`PATTERN B`)** |
| ![빈판](docs/screenshots/12_empty_preset.png) | ![패턴전환](docs/screenshots/13_pattern_switch_toast.png) |
| **v1.1.2 `SONG` 모드 — 깔끔한 3성부 (00:02, VOICE 3/6)** | **v1.1.2 `SONG` 모드 — 절반 지점 (01:22 / 02:45)** |
| ![song1](docs/screenshots/14_song_mode_clean_voices.png) | ![song2](docs/screenshots/15_song_mode_halfway.png) |
| **v1.1.2 `SONG` 모드 — 01:39 (2/6 voices)** | **v1.1.2 `SONG` 모드 — STOP (일시정지)** |
| ![song3](docs/screenshots/16_song_mode_late.png) | ![song4](docs/screenshots/17_song_mode_paused.png) |

*(스크린샷은 ROM과 **완전히 같은** `source/game.c` · `source/gfx.c` 를 PC에서 컴파일한
`tools/preview.c`로 찍은 실제 256×192 두 화면입니다. 위=스튜디오 비주얼라이저, 아래=터치 스텝 시퀀서)*

---

## 🕹️ 무엇을 할 수 있나요?

### 위 화면 — 스튜디오 비주얼라이저
- 민트 `ㅌ` **트래버**가 헤드폰을 쓰고 드럼스틱을 들고 **박자에 맞춰 고개를 끄덕입니다**
  (16분음이 아니라 **한 박자/4분음표마다** 0→6px로 정확히 동기화). 눈도 가끔 깜빡입니다.
- **16칸 플레이헤드 LED 바**: 현재 스텝이 밝게 빛나고, 소리가 있는 스텝은 민트 테두리로 표시됩니다.
- **4채널 EQ 미터** (`KICK` / `SNARE` / `HIHAT` / `LEAD`): 각 타격 순간 7칸 세그먼트가 차오르고 서서히 줄어듭니다.
- 큰 **BPM** 숫자, 현재 **패턴(A/B/C/D)**, **프리셋 이름**, **PLAY/STOP** 상태, 플레이 중 떠오르는 음표,
  그리고 `SAVED!` · `LOADED!` · `CLEARED` · `420 BPM!!` 같은 **토스트 메시지**.
- **420 BPM GOLD TURBO** 이스터에그를 열면 배경·트래버·LED·버튼이 전부 **골드 420** 테마로 바뀌고 반짝이별이 떠다닙니다!

### 아래 화면 — 터치 스텝 시퀀서
- **4 트랙 × 16 스텝 그리드** (스타일러스/손가락으로 누르기 편한 12×26px 셀):
  1. **`KICK`** — 170→72 Hz 피치 드롭 톤 킥 (PSG 펄스 50%)
  2. **`SNARE`** — 노이즈 버스트 + 짧은 바디 톤
  3. **`HIHAT`** — 짧고 밝은 하이 노이즈 틱
  4. **`LEAD`** — **C 마이너 펜타토닉** (C4 · Eb4 · F4 · G4 · Bb4 · C5 · Eb5 · G5) 8음 스퀘어 신디사이저.
     셀 안에 **음 번호(0~7)와 높이 막대**가 그려집니다.
- **강조(액센트)**: 드럼 셀에 `B`를 누르면 `ACCENT`가 켜지고(흰 점 표시) 더 크게 때립니다.
- **4 패턴(A/B/C/D)**: 재생 중에도 `PAT A/B/C/D` 버튼이나 `L`/`R`로 **실시간 전환**!
- **5 프리셋**: `MINT GROOVE`(120) · `DERBY RUN`(140) · `CHIP BOSS`(160) · **`JUMP DASH`(136)** · `EMPTY`(120).
  `PRESET` 버튼이나 `SELECT`로 순환하며, 불러오면 그 프리셋의 4패턴·BPM·웨이브가 한 번에 세팅됩니다.
- **웨이브(듀티)**: `WAVE` 버튼으로 LEAD 파형을 `12% / 25% / 50% / 75%` 듀티로 변경.
- **CLEAR**: 현재 패턴만 비웁니다. **SOUND**: 음소거 토글.
- **SAVE / LOAD**: SD 카드에 `trevor_beat.sav` (282바이트, `TRBT` v1 + CRC32)로 저장/불러오기.
  SD가 없으면(에뮬레이터 등) `NO SD - RAM MODE`라고 알려 주고 RAM에서 그대로 동작합니다.

### 🎮 조작표

| 동작 | 터치 (아래 화면) | 버튼 (NDS) |
| --- | --- | --- |
| 재생 / 정지 | `PLAY` / `STOP` | `START` |
| 스텝 켜기/끄기 | 그리드 셀 탭 | 방향키로 커서 이동 + `A` |
| LEAD 음정 바꾸기 | `NOTE` 버튼 | LEAD 행에서 `B` |
| 드럼 액센트 | — | 드럼 행에서 `B` |
| BPM − / + | `-` / `+` 꾹 누르면 빠르게 반복 | `X` / `Y` (꾹 누르면 반복) |
| 패턴 A/B/C/D | `PAT A/B/C/D` 버튼 | `L` / `R` |
| 프리셋 순환 | `PRESET` 버튼 | `SELECT` |
| 웨이브 듀티 | `WAVE` 버튼 | — |
| 현재 패턴 지우기 | `CLEAR` 버튼 | — |
| 저장 / 불러오기 | `SAVE` / `LOAD` 버튼 | — |
| 소리 켜기/끄기 | `SOUND` 버튼 | — |
| **420 TURBO** | BPM이 42일 때 **BPM 숫자 탭** (또는 해금 후 `420` 버튼) | **`X`+`Y` 동시에** |
| **전곡 `SONG` 모드 켜기/끄기** | 아래 줄 **`SONG`** 버튼 (SONG 페이지에선 `EXIT`) | **`L`+`R` 동시에** |
| SONG 재생/정지 | `PLAY` / `STOP` | `START` |
| SONG 처음부터 | `RESTART` | — |
| SONG 반복 켜기/끄기 | `LOOP ON` / `LOOP OFF` | — |
| SONG 원하는 위치로 이동 | 타임라인 그래프 탭 | — |

---

## 🎧 v1.1.2 `SONG` 모드 — "픽셀 속 점프 대시 (Remastered)" CLEAN MELODY 전곡 연주

내 곡 **"픽셀 속 점프 대시 (Remastered)"** 를 Spotify **Basic Pitch**로 MIDI 변환한 파일을 DS 칩튠으로 연주합니다.
원본 전사(2,030음)는 8비트 하이퍼팝 믹스에서 나온 잔뜩 낀 음표라 주 멜로디가 잘 안 들렸기 때문에,
**v1.1.2 Clean Melody Edition**은 `tools/midi2c.py` 단계에서 잡음을 걷어 내고 **최대 3성부(887음)** 로 깔끔하게 정리해 넣습니다.

| 사실 | 값 |
| --- | --- |
| 원본 MIDI | Basic Pitch 변환 파일 (16,549바이트, SMF format 1, 2트랙, `ppq = 480`, tempo 메타 없음 = 120 BPM) |
| 원본 음표 수 | 2,030개 note-on / 2,030개 note-off (FIFO 페어링, 유실 0) |
| **클린 음표 수** | **887개** (LEAD 474 · BASS 381 · MID 32), 동시 발음 **최대 3개** |
| 걸러낸 음표 | 유령음(vel < 52) 800 · 짧은 약음 블립(dur < 12 & vel < 68) 236 · 옥타브 배음 46 · 안쪽 화음/중복 잡음 61 |
| 음역 | MIDI 31..84 = **G1..C6** (원본은 31..87, 세기 52..97) |
| 타이밍 | 960틱 = 1초 → **16틱 = 1프레임(60fps)**, `frame = round(tick / 16)` |
| 길이 | 마지막 노트오프 프레임 9,890 → 꼬리 10프레임 포함 **9,900프레임 = 165.00초(60fps 표기) = 02:45** (v1.1.1과 동일) |
| ROM 데이터 | `source/song_jump_dash.h` — `SongEvent[887]` (6바이트 × 887 = **5,322바이트**) + 64칸 에너지 그래프 64바이트 |

**클린 멜로디 정리 규칙 (`tools/midi2c.py`, 파이썬 표준 라이브러리만)**
- 1) **유령음 제거**: velocity < 52 인 약한 잔향·번짐 음을 버립니다 (원본 2,030 → 1,230).
- 2) **짧은 잡음 블립 제거**: 12프레임 미만이면서 velocity < 68 인 짧은 배음 칩을 버립니다 (→ 994).
- 3) **옥타브 배음 정리**: 2프레임 안에 같은 계열의 옥타브(12·24반음) 쌍이 울리면 8 이상 약한 쪽을 버립니다 (→ 948).
- 4) **3성부 역할 배치**: 남은 음을 세 개의 단선율(monophonic) 역할에 배치합니다 (→ 887, 안쪽 화음·중복 61개 제거).
  - **LEAD** = 그 시점 가장 높은 음 (MIDI 55 = G3 이상) — 주 멜로디
  - **BASS** = 가장 낮은 음 (MIDI 51 = D#3 이하) — 베이스 앵커
  - **MID** = 나머지 중 **velocity ≥ 65** 로 진짜 힘있게 울리는 화성음 1개만 (52..71, 리드 대역 72 이상 제외)
  - 같은 역할에 새 음이 오면 이전 음을 그 지점에서 정확히 끊어(legato mono cut) 동시 발음이 **절대 3개를 넘지 않습니다**.
- `python3 tools/midi2c.py --raw input.mid out.h` 로 실행하면 v1.1.0의 손대지 않은 원본 표도 그대로 다시 만들 수 있습니다.

**소리내는 방법 (하드웨어 타이머 2/3 없이)**
- `tools/midi2c.py` (파이썬 표준 라이브러리만)가 MIDI → `source/song_jump_dash.h` 를 생성합니다.
- `game.c` 는 6개의 **보이스 슬롯(0..5)** 을 두고 매 프레임 노트를 배정합니다. 클린 표는 동시에 3음까지만 울리므로
  여유 슬롯이 항상 있어 **887개 전부가 한 번도 생략되지 않고** 울립니다 (6개가 모두 바쁠 때를 대비한
  "가장 낮은 음 = 베이스 앵커 보호 + `midi*2 + vel` 최하점 놓기" 정책은 안전망으로 남아 있습니다).
- `main.c` 는 슬롯 0..5를 DS PSG 톤 채널 **8..13** 에 1:1로 매핑해 `soundPlayPSG` → `soundSetFreq`/`soundKill` 로
  울립니다. 주파수는 정확히 `440 × 2^((midi-69)/12)` Hz, 안전 범위 **64..8000 Hz** 로 클램프.
  듀티는 BASS 50% · MID 25% · LEAD 12% 이고, v1.1.2 볼륨은 **멜로디(LEAD)를 앞으로** 끌어올리고
  (**+16**, 12% 듀티 대역 / **+12**, C4~B4 / +6, 낮은 멜로디) 50% 듀티 베이스는 **−12** 로 눌러 주 멜로디가 가장 또렷하게 들립니다.
- `STOP` / `SONG` 종료 / `RESTART` / 타임라인 `SEEK` 때마다 `STRIG_STOP` 을 보내 6개 채널을 모두 `soundKill` 합니다.
  SFX·징글은 곡 보이스가 5개 이상일 때는 스스로 조용해져 곡을 방해하지 않습니다.

**SONG 페이지에서 보이는 것**
- 위 화면: 큰 **`MM:SS`** 시계와 `TOTAL 02:45`, **`VOICE n/6`** 발음 수(이제 최대 3/6), 곡 제목 `JUMP DASH (CLEAN)`,
  **`BASS` / `MID` / `LEAD` 3밴드 EQ 미터**(실제로 울리는 보이스로 구동), 전체 폭 **진행 바**,
  그리고 보이스 에너지에 따라 더 신나게 고개를 끄덕이는 민트 `ㅌ` **DJ 트래버**.
- 아래 화면: `STOP/PLAY` · `RESTART` · `LOOP ON/OFF` · `SOUND` · `EXIT` 버튼,
  `NOW PLAYING 01:22 / 02:45 50%` · `887 NOTES`, **64칸 타임라인 그래프**(탭하면 그 위치로 이동),
  **6개 보이스 스트립**(V1..V6: 음이름 · velocity · 남은 길이만큼 줄어드는 7칸 미터 — 동시에 3개만 켜지고 V4~V6는 `---`),
  그리고 아래 안내줄 `CLEAN MELODY - 887 NOTES, 3 VOICES`.
- `SONG` 모드에서는 시퀀서 그리드·패턴·BPM·프리셋이 **잠겨** 있어 곡이 끝나고 `EXIT`(또는 `L`+`R`)로 돌아와도
  패턴이 그대로 보존됩니다. 세이브 파일(`trevor_beat.sav`, 282바이트 v1)은 바뀌지 않았습니다.

### 🔁 `LOOP` 과 끝 동작
- `LOOP ON`(기본값): 프레임 9,899 다음에 0으로 되감아 계속 재생합니다.
- `LOOP OFF`: 프레임 9,900에서 멈추고 `SONG END` 토스트를 띄운 뒤 6개 보이스를 모두 끕니다. `PLAY`를 누르면 처음부터 다시.
- `STOP`은 **일시정지**(위치 유지), `PLAY`는 이어서 재생, `RESTART`는 0번 프레임부터 즉시 재생입니다.

### 🥚 숨겨진 이스터에그 — `420 BPM GOLD TURBO`
1. `X`를 꾹 눌러(또는 `-` 터치를 꾹 눌러) BPM을 **42**로 맞추면 숫자가 금색으로 바뀌고 `42?? TAP BPM!` 토스트가 뜹니다.
2. 그 상태에서 **BPM 숫자 상자를 터치**하면 — 짜잔! **`420 BPM!!`** 골드 테마로 폭발합니다.
   (또는 언제든 `X`+`Y`를 동시에 누르면 잠금 해제/토글!)
3. 한 번 해금하면 아래 오른쪽에 금색 **`420`** 버튼이 나타나 언제든 켜고 끌 수 있습니다.
   다시 BPM 상자를 터치하거나 `-`/`+`를 누르면 원래 BPM으로 돌아옵니다.

---

## 🏆 `JUMP DASH` — 아케이드 보너스 프리셋 (136 BPM)

`JUMP DASH`는 **픽셀 속을 점프하고 대시하며 코인을 먹는 아케이드 게임** 같은 분위기의 **오리지널 칩튠 트리뷰트 프리셋**입니다.
곡 제목과 가사에서 영감을 받아 새로 만든 **내장 시퀀서 패턴**이며,
- 사용자의 AI 제작곡 **"픽셀 속 점프 대시 (Remastered)" MP3를 필사(전사)한 것이 아닙니다.**
- MP3 오디오를 포함하지 않습니다. (ROM에는 오직 PSG 칩튠만 들어 있습니다.)
- *(v1.1.2의 `SONG` 모드는 이 프리셋과 별개로, Basic Pitch로 변환된 MIDI 파일을 클린 3성부로 정리해 연주합니다 — 위 `SONG 모드` 절 참고!)*

**FFT 분석으로 추정한 특징** — MP3 165.96초 중 가장 큰 4초 구간(158.0초~)의 지배적 피치와 추정 템포는
**136 BPM**, 16스텝 지배음 `F-F-F-F A-A D-D F-F D-D E-E D Bb` 였습니다.
이 지배음 **윤곽(contour)** 을 시퀀서의 8음 **C 마이너 펜타토닉**에 최대한 가깝게 옮겨 패턴 A의 LEAD를
`6-6-6-6 7-7 5-5 6-6 5-5 6-6 5-4` (**Eb5 Eb5 Eb5 Eb5 · G5 G5 · C5 C5 · Eb5 Eb5 · C5 C5 · Eb5 Eb5 · C5 Bb4**)로 넣었습니다.
(지배 피치 추정 기반의 근사 매핑일 뿐, 보컬/전체 멜로디를 채보한 것은 아닙니다.)

| 패턴 | LEAD (0=C4 1=Eb4 2=F4 3=G4 4=Bb4 5=C5 6=Eb5 7=G5) | 느낌 |
| --- | --- | --- |
| **A** | `6666775566556654` | 추출된 훅 윤곽 그대로, 16분음 아케이드 리드 |
| **B** | `6677556655445577` | 2단 점프! 통통 튀는 변주 |
| **C** | `4455667744556677` | 코인 방 — 위아래로 굴러가는 펜타토닉 |
| **D** | `4455667755667777` | 스테이지 클리어! 끝까지 치솟는 상승 런 |

드럼도 `KICK` 바운시 싱코페이션 + `SNARE` 2·4박 + `HIHAT` 오프비트 액센트로 136 BPM에 맞춰져 있습니다.
`SELECT`를 세 번 눌러(`MINT GROOVE → DERBY RUN → CHIP BOSS → JUMP DASH`)바로 들어 보세요!

---

## 💾 SD 세이브 파일 — `trevor_beat.sav`

- **282바이트 고정 포맷**: `TRBT` 매직 · `version = 1` · size(282) · **CRC32**(bytes 12..281)
- 내용: 4패턴×4트랙×16스텝(256바이트) + BPM + 웨이브 + 현재 패턴 + 420 해금 여부 + 커서 위치 + 사운드 + 프리셋.
- ROM과 같은 폴더(TWiLight Menu++ 실행 경로)에 저장됩니다. 임시 파일(`trevor_beat.tmp`)에 쓴 뒤 교체하고,
  깨진/잘린/미래 버전/범위 밖 값 세이브는 **조용히 거부**합니다.
- `fatInitDefault()`가 실패하면 RAM 모드로 계속 플레이합니다.

---

## 🛠️ 빌드 & 테스트

### NDS ROM (devkitARM + libnds v2)
```bash
export DEVKITPRO=/opt/devkitpro
export DEVKITARM=$DEVKITPRO/devkitARM
make -j$(nproc)          # -> trevor-beat-ds.nds
```
GitHub Actions(`.github/workflows/main.yml`)는 `devkitpro/devkitarm:latest` Docker 이미지로 자동 빌드하고,
`v*` 태그를 푸시하면 릴리즈에 `.nds`와 `.sha256`을 첨부합니다. `ci/build.yml`에 같은 워크플로 사본이 있습니다.

### 호스트 테스트 / 미리보기 (컴파일러만 있으면 됨)
```bash
zig cc -O2 -std=c99 -Wall -Wextra -Werror -o preview tools/preview.c source/game.c source/gfx.c
./preview checks              # 230개 로직·타이밍·프리셋·저장·SONG 클린 3성부 전곡 검증
./preview fuzz 20000          # 20,000프레임 랜덤 입력 + 렌더 불변식
./preview shots shots         # 256x384 듀얼 스크린 PPM 스크린샷
python3 tools/ppm2png.py shots
python3 tools/midi2c.py input.mid source/song_jump_dash.h   # 클린 3성부 MIDI 테이블 재생성 (--raw 로 원본)
```
`source/main.c`도 같은 스텁 헤더(`tools/nds_stub/`)로 `-Wall -Wextra -Werror` 경고 0으로 컴파일 확인합니다.

### DSi에 넣는 방법 (TWiLight Menu++)
1. 릴리즈에서 `trevor-beat-ds.nds`를 내려받습니다.
2. SD카드의 `sd:/roms/nds/` 폴더에 복사합니다.
3. TWiLight Menu++에서 **TREVOR BEAT DS**를 실행하고, 이어폰/스피커를 준비한 뒤 `PLAY`! 🎧

---

## 📁 프로젝트 구조
```
source/game.c, game.h   하드웨어 없는 시퀀서 + SONG 모드 로직 + 256×192 두 화면 렌더러 (호스트/NDS 공용)
source/song_jump_dash.h v1.1.2 SONG 데이터 — 클린 3성부 887개 SongEvent MIDI 테이블 (midi2c.py 생성, 5,322B)
source/gfx.c, gfx.h     BGR555 소프트웨어 렌더러 + 5×7 폰트
source/font.h           ASCII 5×7 비트맵 폰트
source/main.c           NDS 플랫폼 레이어 (libnds v2 / calico 안전 코드, PSG 보이스, libfat 저장)
tools/midi2c.py         표준 MIDI → source/song_jump_dash.h 변환기 + v1.1.2 클린 멜로디 필터 (파이썬 표준 라이브러리)
tools/preview.c         호스트 스크린샷 + 자동 테스트 하네스
tools/ppm2png.py        PPM → 2배 선명 PNG 변환
tools/nds_stub/         main.c 경고 검사용 libnds/libfat 스텁
docs/screenshots/       미리보기 PNG (ROM과 같은 코드로 렌더)
.github/workflows/      GitHub Actions 자동 빌드 / 릴리즈
ci/build.yml            워크플로 사본
```

## ⚠️ 하드웨어 안전 메모 (libnds v2 / calico)
- **하드웨어 타이머를 전혀 건드리지 않습니다.** v1.1.1부터 메인 루프는 calico가 소유한 틱 카운터를 읽기만 해서(`tickInit()` + `tickGetCount()`, 523,655 Hz = SYSTEM_CLOCK/64) 실제 경과한 VBlank 프레임(59.8261 Hz)을 Q8 고정소수점으로 셉니다. 렌더링이 30fps로 떨어져도 `game_update()`·트리거 처리·`voices_update()`·`jingle_update()`를 **elapsed(1~6)회 따라잡아 실행**하고 렌더링은 한 번만 합니다. 입력 edge(`keys_down`/`touch_down`)는 첫 번째 따라잡기 틱에만 전달해 버튼·터치가 두 번 발동하지 않습니다. 템포는 VBlank 프레임 누적기(`step_acc += bpm*4; 3600 단위`)로 계산합니다.
- `powerOn(POWER_ALL_2D)` → `MODE_5_2D` → `bgInit(BgType_Bmp16)` → RAM 프레임버퍼 → `DC_FlushRange` → VBlank `dmaCopyWords`.
- `while (pmMainLoop())`로 lid sleep·전원 버튼·소프트 리셋을 calico에 맡깁니다.
- PSG: `soundPlayPSG`(채널 8~13, 6개) / `soundPlayNoise`(14~15, 2개)를 보이스 풀·스틸링으로 관리하고,
  주파수는 안전 범위(64Hz~8kHz)로 제한합니다. 음소거 시 `soundDisable()`.
- v1.1 SONG 보이스도 같은 6개 PSG 톤 채널(8~13)만 사용하며 SFX보다 우선 유지됩니다. v1.1.2 클린 표는 동시에 최대 3개(LEAD/BASS/MID)만 울려 여유 채널이 항상 있습니다. `voices_update()`는 v1.1.1부터
  렌더링 프레임이 아니라 **실제 VBlank 따라잡기 틱마다** 1회씩 실행되므로 음 길이도 실제 시간대로 유지되며, 하드웨어 타이머를 전혀 쓰지 않습니다.

---

*TREVOR PET DS · DERBY DS · TREVOR BEAT DS — cheolgwongwon-crypto*
