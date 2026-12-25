// Plays the blocks player.js renders, and tells the page of each as it is
// heard.

class CarveProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this.blocks = [];
    this.at = 0; // frames of the first already played
    this.source = null;
    this.port.onmessage = ({ data }) => {
      this.source = data.port;
      this.source.onmessage = ({ data: block }) => this.blocks.push(block);
    };
  }

  process(_, [output]) {
    const frames = output[0].length;
    let done = 0;
    // Runs dry only when an edit took longer than what was rendered ahead:
    // silence, until there is more.
    while (done < frames && this.blocks.length) {
      const block = this.blocks[0];
      if (this.at === 0) this.port.postMessage(block.at);
      const n = Math.min(frames - done, block.left.length - this.at);
      output[0].set(block.left.subarray(this.at, this.at + n), done);
      output[1]?.set(block.right.subarray(this.at, this.at + n), done);
      done += n;
      this.at += n;
      if (this.at === block.left.length) {
        this.blocks.shift();
        this.at = 0;
        this.source.postMessage(0);
      }
    }
    return true;
  }
}

registerProcessor("carve", CarveProcessor);
