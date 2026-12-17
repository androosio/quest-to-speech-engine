// The quests in the hero, read aloud. Each clip in assets/voices/ is the voice engine reading that quest's text;
// starts holds the second each word starts in it. Change a text, and both have to be made again.
const QUESTS = {
  troll: { // caribbean_v2_male sp:3
    reader: "troll",
    title: "The Spirits Speak Up",
    text: "Come sit with me, hunter. For years the quest givers stood here, moving their lips without a sound. Now the spirits have given us our voices back. So close your eyes, rest your feet, and let me do the reading.",
    starts: [0.0,0.34,0.72,0.94,1.38,2.24,2.66,3.1,3.3,3.64,4.06,4.36,4.98,5.64,5.84,6.2,6.5,6.74,7.66,8.16,8.38,8.84,9.12,9.38,9.62,9.82,10.3,11.2,11.76,12.24,12.48,13.2,13.64,13.88,14.4,14.76,15.02,15.18,15.4,15.6],
  },
  nightelf: { // american_calm_v2_female sp:4
    reader: "night elf",
    title: "Whispers Worth Hearing",
    text: "The whispers never stop and most of them lie. This one does not. Open a quest in the game, and its voice is made there and then, on your own machine. Listen, and you will hear the difference.",
    starts: [0.0,0.16,0.72,1.14,1.94,2.38,2.74,2.94,3.12,3.9,4.42,4.8,5.22,6.06,6.64,6.82,7.14,7.34,7.44,7.94,8.12,8.3,8.66,8.82,9.16,9.5,9.7,10.22,10.46,10.64,10.94,11.98,12.76,13.04,13.22,13.44,13.78,14.04],
  },
  dwarf: { // scottish_v2_male sp:1
    reader: "dwarf",
    title: "Rest Your Eyes",
    text: "Put your feet up, paladin, and set that heavy book down. You've read enough quest text for one lifetime. From now on, I'll do the reading and you'll do the fighting! That sounds like a fair bargain to me!",
    starts: [0.0,0.18,0.34,0.62,0.96,1.58,1.8,2.04,2.26,2.58,2.88,3.56,4.08,4.28,4.58,4.94,5.3,5.54,5.8,6.76,7.2,7.42,7.92,8.22,8.36,8.5,8.82,9.18,9.4,9.54,9.7,10.52,10.96,11.3,11.52,11.62,11.98,12.5,12.68],
  },
  goblin: { // american_brash_v2_male sp:1
    reader: "goblin",
    title: "Two Little Downloads",
    text: "Listen up, rogue, because time is money! If you want quests that talk, then you've come to the right place. Two little downloads, and we're good to go!",
    starts: [0.0,0.38,0.9,1.52,2.0,2.44,2.7,3.44,3.96,4.08,4.38,4.86,5.12,5.68,6.06,6.26,6.56,6.74,6.9,7.2,8.06,8.6,8.92,9.64,10.38,10.76,11.12,11.38],
  },
  tauren: { // native_american_v2_male sp:2 ("shaman" is given to the engine as "shahman", as the addon does)
    reader: "tauren",
    title: "Stories by the Fire",
    text: "Welcome, shaman. Long before my people wrote their stories down, we spoke them by the fire, so that the young would remember. A quest should be told the same way. Sit with me a while, and listen.",
    starts: [0.0,1.06,1.8,2.36,2.68,2.88,3.16,3.44,3.68,4.14,4.78,4.98,5.32,5.48,5.66,5.8,6.48,6.68,6.84,7.0,7.22,7.48,8.32,8.66,9.08,9.3,9.46,9.76,9.98,10.26,10.94,11.44,11.66,11.88,12.04,12.66,12.92],
  },
  orc: { // american_deep_v2_male sp:0
    reader: "orc",
    title: "Eyes on the Road",
    text: "Stand tall, druid. No orc walks with a scroll held in front of the eyes, not with wolves on the road. I will call you by your name, and I will read you your orders. You keep watch, and keep your weapon close.",
    starts: [0.0,0.62,1.48,2.44,2.88,3.2,3.54,3.72,3.92,4.22,4.6,4.78,4.94,5.08,5.18,5.9,6.26,6.48,6.96,7.14,7.26,8.06,8.5,8.7,9.0,9.2,9.46,9.66,10.32,10.64,10.78,10.98,11.26,11.48,11.72,12.66,13.08,13.42,14.16,14.38,14.7,14.92,15.38],
  },
  draenei: { // eastern_european_v2_male sp:0
    reader: "draenei",
    title: "Many Worlds, One Engine",
    text: "Be welcome, priest. We have crossed many worlds, and on every one of them the people had stories to tell. Now you may hear them, in the old lands and in the new. One voice engine serves them all.",
    starts: [0.0,0.22,1.14,1.9,2.32,2.54,2.92,3.24,4.04,4.3,4.52,4.96,5.18,5.36,5.58,5.78,6.12,6.38,6.86,7.12,7.74,8.28,8.54,8.74,9.04,9.5,9.76,9.9,10.18,10.7,10.98,11.14,11.28,12.0,12.52,12.94,13.42,13.98,14.18],
  },
  spirithealer: { // american_character_v2_female sp:14
    reader: "Spirit Healer",
    title: "Before You Go Back",
    text: "You have fallen, warrior. Do not be afraid, for it happens to everyone who stands in the fire. Rest here a moment, while I read to you. Then return to your body, and next time, try to move.",
    starts: [0.0,0.18,0.4,1.1,2.0,2.3,2.6,2.82,3.3,3.74,3.88,4.22,4.42,4.9,5.12,5.44,5.58,5.66,6.54,6.82,7.04,7.2,7.5,7.84,7.98,8.24,8.42,8.82,9.38,9.76,9.98,10.12,10.46,10.84,11.12,11.48,11.78,12.0],
  },
};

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
