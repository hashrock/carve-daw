// What a video can end with: Carve's name coming together out of one line, on
// black. src/visual/LogoEnding.cpp, whose numbers these are: the mark in the
// units of carve.svg, the times in seconds.

export const LOGO_SECONDS = 4.2;

const LEFT = 5, RIGHT = 95, TOP = 26, BOTTOM = 75, NOTCH = 50.625, DEPTH = 12;
// How far a notch reaches to either side for each unit of its depth.
const SLOPE_LEFT = (NOTCH - 43) / DEPTH, SLOPE_RIGHT = (58.25 - NOTCH) / DEPTH;
const LINES = 12, LINE = (BOTTOM - TOP) / LINES;

// "Carve" in Host Grotesk 500 (SIL Open Font License 1.1; see NOTICE.md), in
// the font's units, the capital 700 high, from the baseline up: where each
// starts, its ink from there, and its outline.
const LETTERS = [
  [0, 32, 671, "M369 0Q265 0 189 -43.99Q113 -87.98 72.5 -166.78Q32 -245.58 32 -349.03Q32 -453.45 72.5 -532.25Q113 -611.05 189 -655.52Q265 -700 369 -700Q493 -700 571 -641.51Q649 -583.01 670 -477.62L548 -477.62Q535 -536.6 489.5 -570.44Q444 -604.28 368 -604.28Q299 -604.28 249 -573.83Q199 -543.37 171.5 -485.84Q144 -428.31 144 -349.03Q144 -269.75 171.5 -213.19Q199 -156.63 249 -125.69Q299 -94.75 368 -94.75Q444 -94.75 489 -127.62Q534 -160.5 549 -221.41L671 -221.41Q650 -116.02 571.5 -58.01Q493 0 369 0Z"],
  [671, 34, 533, "M214 0Q156 0 115.5 -19.55Q75 -39.11 54.5 -71.54Q34 -103.97 34 -142.12Q34 -217.48 91 -258.49Q148 -299.51 241 -299.51Q283 -299.51 316 -293.31Q349 -287.11 370 -280.43L370 -302.37Q370 -357.69 338.5 -384.4Q307 -411.11 255 -411.11Q216 -411.11 186 -395.85Q156 -380.58 148 -342.43L42 -342.43Q48 -393.94 78.5 -427.8Q109 -461.66 155 -478.83Q201 -496 255 -496Q363 -496 421.5 -444.49Q480 -392.98 480 -302.37L480 -175Q480 -137 484.5 -120Q489 -103 499.5 -98.5Q510 -94 528 -94L533 -94L533 0L509 0Q459 0 425.5 -15Q392 -30 379 -75Q355 -47.69 314 -23.85Q273 0 214 0ZM236 -82.03Q274 -82.03 301 -99.68Q328 -117.32 344.5 -146.42Q361 -175.51 365 -208.89Q343 -214.62 313 -220.34Q283 -226.06 252 -226.06Q199 -226.06 172 -205.08Q145 -184.09 145 -149.75Q145 -120.18 169 -101.11Q193 -82.03 236 -82.03Z"],
  [1224, 50, 347, "M160 0L50 0L50 -496L160 -496L160 -415.65Q178 -453.34 208 -474.67Q238 -496 278 -496L347 -496L347 -397.79L267 -397.79Q233 -397.79 209 -379.44Q185 -361.09 172.5 -322.4Q160 -283.71 160 -224.19Z"],
  [1588, 26, 527, "M342 0L211 0L26 -496L141 -496L277 -105L412 -496L527 -496Z"],
  [2091, 27, 522, "M279 0Q205 0 148.5 -31Q92 -62 59.5 -117.32Q27 -172.65 27 -246.09Q27 -319.54 59 -376.29Q91 -433.05 148 -464.52Q205 -496 280 -496Q353 -496 407.5 -465.48Q462 -434.95 492 -383.45Q522 -331.94 522 -268.03L522 -248Q522 -236.55 520 -223.2L135 -223.2Q138 -184.09 155 -155.48Q175 -121.14 207.5 -103.97Q240 -86.8 279 -86.8Q323 -86.8 353 -105.88Q383 -124.95 397 -157.38L508 -157.38Q495 -112.55 463.5 -76.78Q432 -41.02 385.5 -20.51Q339 0 279 0ZM137 -293.78L412 -293.78Q409 -347.2 371.5 -378.68Q334 -410.15 280 -410.15Q241 -410.15 208 -393.46Q175 -376.77 155 -345.29Q142 -323.35 137 -293.78Z"],
];
const SCALE = (BOTTOM - TOP) / 700, WORD = RIGHT + 16 - 32 * SCALE, CENTRE = (LEFT + WORD + 2613 * SCALE) / 2;

const mix = (a, b, amount) => a + (b - a) * amount;
const clamp = (v, low, high) => Math.min(high, Math.max(low, v));
// How far `t` is on its way from `start` to `end`.
const along = (t, start, end) => clamp((t - start) / (end - start), 0, 1);
// A sine's ease: nothing in it is sudden.
const soft = (p) => (1 - Math.cos(Math.PI * p)) / 2;
const inOut = (p) => (p < 0.5 ? 16 * p ** 5 : 1 - (2 - 2 * p) ** 5 / 2);
const outQuint = (p) => 1 - (1 - p) ** 5;

let outlines = null; // made where there is a Path2D
const lettersOf = () =>
  (outlines ??= LETTERS.map(([x, , , d]) => {
    const path = new Path2D();
    path.addPath(new Path2D(d), { a: SCALE, b: 0, c: 0, d: SCALE, e: WORD + x * SCALE, f: BOTTOM });
    return path;
  }));

function polygon(points) {
  const path = new Path2D();
  points.forEach(([x, y], i) => (i ? path.lineTo(x, y) : path.moveTo(x, y)));
  path.closePath();
  return path;
}
const mark = () => polygon([[LEFT, TOP], [43, TOP], [NOTCH, TOP + DEPTH], [58.25, TOP], [RIGHT, TOP], [RIGHT, BOTTOM], [LEFT, BOTTOM]]);

// One line with its notch, `width` thick measured downwards, so that lines as
// thick as they are apart leave no gap. `even` thickens the notch's slopes to
// look as thick as the rest, which only a thin line wants.
function lineAt(y, x, depth, width, even) {
  const at = (v) => clamp(v, LEFT, RIGHT), slope = (SLOPE_LEFT + SLOPE_RIGHT) / 2;
  const under = depth + (Math.hypot(1, slope) / slope - 1) * width * even;
  return polygon([
    [LEFT, y], [at(x - depth * SLOPE_LEFT), y], [x, y + depth], [at(x + depth * SLOPE_RIGHT), y], [RIGHT, y],
    [RIGHT, y + width], [at(x + under * SLOPE_RIGHT), y + width], [x, y + under + width], [at(x - under * SLOPE_LEFT), y + width], [LEFT, y + width],
  ]);
}

// The lines open out of one, a wave goes down through their notches, and they
// close up into the mark.
function drawLines(g, t, closing, filling) {
  g.save();
  const drawn = soft(along(t, 0, 0.45));
  g.beginPath();
  g.rect(50 - 46 * drawn, -300, 92 * drawn, 300 + mix(400, BOTTOM, soft(along(t, 1.6, 2.5))));
  g.clip();
  const open = soft(along(t, 0.3, 1.1)), swing = 21 * soft(along(t, 0.4, 1.3)), width = mix(mix(2, 1.7, closing), LINE + 0.9, filling);
  // From the bottom up: each hides the one under it behind its notch.
  for (let i = LINES; --i >= 0; ) {
    const settled = soft(along(t, 1.6 + i * 0.02, 2.45 + i * 0.02));
    const y = mix(50.5 + (i - (LINES - 1) / 2) * 5.2 * open - 3, TOP + i * LINE, settled);
    const x = mix(NOTCH + swing * Math.sin(t * 2.4 - i * 0.6), NOTCH, settled), depth = mix(7, DEPTH, settled);
    g.fillStyle = "#000";
    g.fill(polygon([[x - depth * SLOPE_LEFT, y], [x, y + depth], [x + depth * SLOPE_RIGHT, y]]));
    g.fillStyle = "#fff";
    g.fill(lineAt(y, x, depth, width, 1 - closing));
  }
  g.restore();
}

// The letters come as the same lines, one letter after another.
function drawWord(g, t) {
  g.fillStyle = "#fff";
  LETTERS.forEach(([x, left, right], i) => {
    const start = 2.3 + i * 0.06, shown = outQuint(along(t, start, start + 0.45));
    if (shown <= 0) return;
    const thick = mix(1.7, LINE + 0.9, inOut(along(t, start + 0.1, start + 0.75)));
    g.save();
    g.clip(lettersOf()[i]);
    for (let line = 0; line < LINES; line++) g.fillRect(WORD + (x + left) * SCALE - 1, TOP + line * LINE, ((right - left) * SCALE + 2) * shown, thick);
    g.restore();
  });
}

// The moment `seconds` into it. `onBlack`: false while what is there is to be
// seen behind the first lines.
export function drawLogo(g, width, height, seconds, onBlack = true) {
  g.save();
  if (onBlack) {
    g.fillStyle = "#000";
    g.fillRect(0, 0, width, height);
  }
  // As large as in the film: for a frame 1920 across, or an upright one, where
  // it takes more of the width.
  const closing = soft(along(seconds, 1.6, 2.7)), scale = (mix(8.6, 4.4, closing) * width) / (width > height ? 1920 : 1700);
  g.translate(width / 2, height / 2);
  g.scale(scale, scale);
  g.translate(-mix(50, CENTRE, closing), -50.5);
  if (seconds >= 3.55) {
    g.fillStyle = "#fff";
    for (const path of [mark(), ...lettersOf()]) g.fill(path);
  } else {
    const filling = soft(along(seconds, 2.45, 3.1));
    drawLines(g, seconds, closing, filling);
    // What the lines leave between them, where they meet, goes under this.
    g.fillStyle = `rgba(255, 255, 255, ${inOut(along(filling, 0.75, 1))})`;
    g.fill(mark());
    drawWord(g, seconds);
  }
  g.restore();
}
