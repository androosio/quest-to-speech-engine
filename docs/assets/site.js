// The quests in the hero, read aloud. Each clip in assets/voices/ is the voice engine reading that quest's text;
// starts holds the second each word starts in it. Change a text, and both have to be made again.
const QUESTS = {
  troll: { // caribbean_v2_male sp:3
    reader: "troll",
    title: "The Spirits Speak Up",
    text: "Come sit with me, hunter. For years the quest givers stood here, moving their lips without a sound. Now the spirits have given us our voices back. So close your eyes, rest your feet, and I will do the reading.",
    starts: [0.0,0.52,0.94,1.16,1.58,2.36,2.68,3.08,3.28,3.64,4.02,4.28,4.86,5.36,5.56,5.94,6.22,6.48,7.34,7.74,7.98,8.46,8.72,8.98,9.22,9.42,9.9,10.7,11.14,11.6,11.82,12.5,12.88,13.12,13.66,13.92,14.12,14.34,14.6,14.82],
  },
  nightelf: { // american_calm_v2_female sp:4
    reader: "night elf",
    title: "Whispers Worth Hearing",
    text: "The whispers never stop and most of them lie. This one does not. Open a quest in the game, and its voice is made there and then, on your own machine. Listen, and you will hear the difference.",
    starts: [0.0,0.36,0.94,1.32,2.12,2.4,2.76,2.96,3.16,3.92,4.38,4.74,5.12,5.88,6.38,6.58,6.88,7.08,7.18,7.76,7.98,8.16,8.52,8.7,9.04,9.4,9.6,10.1,10.32,10.52,10.78,11.72,12.5,12.8,13.0,13.22,13.54,13.78],
  },
  dwarf: { // scottish_v2_male sp:1
    reader: "dwarf",
    title: "Rest Your Eyes",
    text: "Put your feet up, paladin, and set that heavy book down. You've read enough quest text for one lifetime. From now on, I'll do the reading and you'll do the fighting! That sounds like a fair bargain to me!",
    starts: [0.0,0.4,0.56,0.82,1.18,1.8,2.0,2.24,2.46,2.76,3.06,3.84,4.2,4.4,4.7,5.06,5.44,5.66,5.9,6.98,7.22,7.42,7.96,8.3,8.46,8.64,8.98,9.48,9.76,9.92,10.08,11.02,11.42,11.86,12.16,12.28,12.7,13.32,13.52],
  },
  goblin: { // american_brash_v2_male sp:1
    reader: "goblin",
    title: "Two Little Downloads",
    text: "Listen up, rogue, because time is money! If you want quests that talk, then you've come to the right place. Two little downloads, and we're good to go!",
    starts: [0.0,0.56,1.0,1.54,1.92,2.32,2.58,3.24,3.64,3.74,4.02,4.48,4.72,5.32,5.7,5.92,6.18,6.36,6.52,6.8,7.8,8.04,8.36,8.98,9.56,9.86,10.12,10.32],
  },
  tauren: { // native_american_v2_male sp:2 ("shaman" is given to the engine as "shahman", as the addon does)
    reader: "tauren",
    title: "Stories by the Fire",
    text: "Welcome, shaman. Long before my people wrote their stories down, we spoke them by the fire, so that the young would remember. A quest should be told the same way. Sit with me a while, and listen.",
    starts: [0.0,1.18,1.9,2.38,2.7,2.88,3.18,3.48,3.7,4.2,4.86,5.16,5.5,5.68,5.86,6.0,6.66,6.88,7.04,7.22,7.44,7.72,8.5,8.82,9.26,9.52,9.7,10.06,10.34,10.64,11.4,11.76,11.98,12.18,12.3,12.94,13.2],
  },
  orc: { // american_deep_v2_male sp:0
    reader: "orc",
    title: "Eyes on the Road",
    text: "Stand tall, druid. No orc walks with a scroll held in front of the eyes, not with wolves on the road. I will call you by your name, and I will read you your orders. You keep watch, and keep your weapon close.",
    starts: [0.0,0.72,1.62,2.46,2.86,3.18,3.5,3.66,3.8,4.16,4.52,4.72,4.88,5.0,5.12,5.82,6.14,6.36,6.84,7.02,7.14,7.86,8.2,8.42,8.76,8.98,9.24,9.48,10.16,10.46,10.6,10.82,11.12,11.34,11.6,12.56,12.84,13.16,13.92,14.14,14.44,14.64,15.08],
  },
  draenei: { // eastern_european_v2_male sp:0
    reader: "draenei",
    title: "Many Worlds, One Engine",
    text: "Be welcome, priest. We have crossed many worlds, and on every one of them the people had stories to tell. Now you may hear them, in the old lands and in the new. One voice engine serves them all.",
    starts: [0.0,0.4,1.34,2.06,2.42,2.64,3.0,3.3,4.16,4.48,4.68,5.08,5.3,5.48,5.68,5.88,6.22,6.46,6.94,7.2,7.72,8.24,8.48,8.7,9.04,9.5,9.74,9.88,10.22,10.82,11.12,11.28,11.44,12.12,12.52,12.92,13.44,14.0,14.22],
  },
  spirithealer: { // american_calm_v2_female sp:3 with {fx:ghost 0.5}, as the addon reads Spirit Healers; 400 ms more between sentences
    reader: "Spirit Healer",
    title: "Before You Go Back",
    text: "You have fallen, warrior. Do not be afraid, for it happens to everyone who stands in the fire. Rest here a moment, while I read to you. Then return to your body, and next time, try to move.",
    starts: [0.0,0.38,0.64,1.56,2.64,3.22,3.46,3.68,4.2,4.94,5.1,5.56,5.82,6.34,6.64,7.08,7.34,7.44,8.68,9.08,9.42,9.66,10.06,10.68,10.88,11.18,11.38,12.06,12.74,13.12,13.36,13.58,13.94,14.66,14.98,15.64,16.0,16.22],
  },
};

// A player's name in a line. In the game the addon puts the player's own name into the text and the engine says it; the site
// can't make speech, so these four are recordings of the engine (1.4.0, the troll's voice again) saying this line with each name.
// Clips are in assets/voices/names/. Change the line or a name, and its clip and starts have to be made again.
const NAMES = {
  'bloodfart-the-flatulent': ['Bloodfart The Flatulent', [0.0,0.48,0.84,1.06,1.66,2.2,2.36,3.32,3.66,4.08,4.3,4.86,5.22,5.38,5.58,5.8,6.02]],
  'john-warcraft': ['John Warcraft', [0.0,0.54,0.92,1.14,1.68,1.9,2.96,3.36,3.82,4.1,4.58,5.14,5.34,5.56,5.84,6.06]],
  'thalindra-moonwhisper': ['Thalindra Moonwhisper', [0.0,0.48,0.82,1.02,1.54,2.12,3.18,3.58,4.02,4.28,4.88,5.32,5.52,5.74,6.0,6.22]],
  'morgrim-ironbrew': ['Morgrim Ironbrew', [0.0,0.52,0.9,1.1,1.7,2.14,3.24,3.6,4.04,4.26,4.88,5.22,5.38,5.58,5.8,6.02]],
};
for (const [file, [name, starts]] of Object.entries(NAMES)) {
  QUESTS[`names/${file}`] = { reader: 'troll', title: QUESTS.troll.title, starts,
    text: `Come sit with me, ${name}. You rest your feet, and I will do the reading.` };
}

const quest = document.getElementById('quest');
const title = document.getElementById('quest-title');
const text = document.getElementById('quest-text');
const readButton = document.getElementById('read');
const reader = document.getElementById('reader');
const races = [...document.querySelectorAll('.race')];
const audio = new Audio();
audio.preload = 'none';
let voice = 'troll';
let words = [];
let frame = 0;

function show(name) {
  voice = name;
  title.textContent = QUESTS[name].title;
  reader.textContent = QUESTS[name].reader;
  words = QUESTS[name].text.split(' ').map((word) => {
    const w = document.createElement('span');
    w.className = 'w';
    w.textContent = word;
    return w;
  });
  text.replaceChildren(...words.flatMap((w) => [w, ' ']));
}

function light(now) {
  words.forEach((w, i) => {
    w.classList.toggle('read', i < now);
    w.classList.toggle('now', i === now);
  });
}

function follow() {
  let now = -1;
  while (now + 1 < words.length && QUESTS[voice].starts[now + 1] <= audio.currentTime) now++;
  light(now);
  frame = requestAnimationFrame(follow);
}

function stop() {
  cancelAnimationFrame(frame);
  audio.pause();
  light(-1);
  quest.classList.remove('is-reading');
  readButton.textContent = 'Read aloud';
}

async function read() {
  stop();
  audio.src = `assets/voices/${voice}.mp3`;
  readButton.textContent = 'Stop reading';
  try {
    await audio.play();
  } catch (e) {
    if (e.name === 'AbortError') return; // another voice was picked while this one was loading
    stop();
    readButton.textContent = "Couldn't play it. Try again";
    return;
  }
  quest.classList.add('is-reading');
  cancelAnimationFrame(frame);
  follow();
}

audio.addEventListener('ended', stop);
readButton.addEventListener('click', () => (readButton.textContent === 'Stop reading' ? stop() : read()));
races.forEach((b) => b.addEventListener('click', () => {
  stop();
  show(b.dataset.voice);
  races.forEach((r) => r.setAttribute('aria-pressed', String(r === b)));
  if (quest.getBoundingClientRect().top > innerHeight / 2) quest.scrollIntoView(); // on a phone it is below the buttons
  read();
}));
show(voice);

// The video: YouTube loads only when it is asked for. Without this script the picture is a link to it.
const film = document.getElementById('film');
film.addEventListener('click', (e) => {
  if (e.ctrlKey || e.metaKey || e.shiftKey) return;
  e.preventDefault();
  stop();
  const box = document.createElement('div');
  box.className = 'film__frame';
  box.innerHTML = '<iframe src="https://www.youtube-nocookie.com/embed/C8Ks0S5hDUU?rel=0&autoplay=1" title="Quest To Speech video" allow="autoplay; encrypted-media; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe>';
  film.replaceWith(box);
  box.firstChild.focus();
});
