import type { TreeSpec } from "./tree.ts";

const GB = 1_000_000_000;

// Synthetic file sizes only. No directories, file names or measurements come from a machine.
function album(stem: string, count: number, gb: number, ext: string): TreeSpec {
  const files: TreeSpec = {};
  const weights = Array.from({ length: count }, (_, i) => 1 + ((i * 13) % 17) / 8);
  const sum = weights.reduce((a, b) => a + b, 0);
  weights.forEach((weight, i) => {
    files[`${stem} ${String(i + 1).padStart(3, "0")}.${ext}`] = Math.round(gb * GB * weight / sum);
  });
  return files;
}

export const FIRST_MAP: TreeSpec = {
  Photos: {
    Coast: album("Beach", 840, 18.5, "jpg"),
    Mountains: album("Trail", 640, 12.2, "jpg"),
    Gardens: album("Flower", 380, 7.8, "heic"),
    Winter: album("Snow", 220, 4.6, "jpg"),
    City: album("Street", 185, 3.4, "jpg"),
  },
  Videos: {
    "Northern lights.mov": 8.2 * GB,
    "Ocean waves.mp4": 6.7 * GB,
    "Time lapse.mov": 4.3 * GB,
    "Sunrise.mp4": 2.8 * GB,
    Clips: album("Clip", 24, 11.6, "mov"),
  },
  Music: {
    Live: album("Concert", 60, 7.6, "flac"),
    Albums: album("Track", 460, 6.3, "mp3"),
    Recordings: album("Take", 45, 4.4, "wav"),
  },
  Downloads: {
    "Map collection.zip": 5.2 * GB,
    "Posters.zip": 3.4 * GB,
    "Photo book.pdf": 1.6 * GB,
    Samples: album("Sound", 48, 3.7, "wav"),
  },
  Backups: album("Archive", 6, 8.2, "zip"),
  Books: album("Volume", 151, 6.5, "pdf"),
  Documents: {
    Journals: album("Journal", 82, 2.9, "pdf"),
    Guides: album("Guide", 42, 1.7, "pdf"),
  },
  Artwork: album("Sketch", 82, 3.5, "png"),
};
