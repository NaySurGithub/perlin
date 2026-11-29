const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const heapsize = 4096;
const heap = new Uint8Array(heapsize);
const peers = [];
const closed = [];
const received = [];
const library = {};
const put = (text, ptr, capacity) => {
  const bytes = new TextEncoder().encode(text).subarray(0, capacity - 1);
  heap.set(bytes, ptr);
  heap[ptr + bytes.length] = 0;
  return bytes.length;
};

class Channel {
  constructor(label, options) {
    this.label = label;
    this.options = options;
    this.readyState = 'connecting';
    this.bufferedAmount = 0;
    this.messages = [];
  }

  open() {
    this.readyState = 'open';
    this.onopen();
  }

  send(bytes) {
    if (this.blocked) {
      const error = new Error('buffer is full');
      error.name = 'OperationError';
      throw error;
    }
    this.messages.push(Array.from(bytes));
  }
}

class Peer {
  constructor() {
    this.iceGatheringState = 'gathering';
    this.sctp = { maxMessageSize: 3 };
    this.channels = [];
    peers.push(this);
  }

  createDataChannel(label, options) {
    const channel = new Channel(label, options);
    this.channels.push(channel);
    return channel;
  }

  async createOffer() { return { type: 'offer', sdp: 'v=0\r\n' }; }
  async setLocalDescription(offer) { this.localDescription = offer; }
  async setRemoteDescription(answer) {
    if (answer.sdp === 'bad') throw new Error('bad SDP');
    this.remoteDescription = answer;
  }

  close() {
    this.connectionState = 'closed';
    this.onconnectionstatechange();
  }

  finishGathering() {
    this.iceGatheringState = 'complete';
    this.onicegatheringstatechange();
  }
}

const globals = {
  ArrayBuffer,
  HEAPU8: heap,
  LibraryManager: { library },
  Module: {
    _malloc: () => heapsize - 8,
    _free: () => {},
    _perlin_nn_on_closed: id => closed.push(id),
    _perlin_nn_on_message: (id, ptr, size, reliable) =>
      received.push([id, reliable, ...heap.slice(ptr, ptr + size)])
  },
  RTCPeerConnection: Peer,
  UTF8ToString: ptr => new TextDecoder().decode(heap.subarray(ptr, heap.indexOf(0, ptr))),
  lengthBytesUTF8: text => Buffer.byteLength(text),
  mergeInto: Object.assign,
  stringToUTF8: put
};
const bridge = path.join(__dirname, '..', 'web', 'library_nethernet.js');
vm.runInNewContext(fs.readFileSync(bridge, 'utf8'), globals, { filename: bridge });
globals.perlinNNPeer = library.$perlinNNPeer;

async function run() {
  const begin = library.perlin_nn_js_begin;
  const state = library.perlin_nn_js_state;
  const setAnswer = library.perlin_nn_js_set_answer;
  const send = library.perlin_nn_js_send;
  const close = library.perlin_nn_js_close;
  const tick = () => new Promise(resolve => setImmediate(resolve));

  begin(10, 0);
  await tick();
  const oldPeer = peers[0];
  assert.equal(state(10), 1);
  oldPeer.finishGathering();
  assert.equal(state(10), 2);
  assert.equal(library.perlin_nn_js_offer(10, 0, 0), 5);

  put('v=0\r\n', 64, 10);
  setAnswer(10, 64);
  await tick();
  assert.equal(oldPeer.remoteDescription.type, 'answer');
  assert.equal(state(10), 2, 'applied SDP does not open a channel');
  const [reliable, unreliable] = oldPeer.channels;
  assert.equal(reliable.label, 'ReliableDataChannel');
  assert.equal(unreliable.label, 'UnreliableDataChannel');
  assert.equal(unreliable.options.ordered, false);
  assert.equal(unreliable.options.maxRetransmits, 0);
  reliable.open();
  assert.equal(state(10), 2);
  unreliable.open();
  assert.equal(state(10), 3);
  assert.equal(library.perlin_nn_js_message_limit(10), 3);

  reliable.blocked = true;
  reliable.bufferedAmount = 128;
  heap.set([1, 70, 71, 0, 72], 128);
  assert.equal(send(10, 128, 5, 3, 1), 1, 'backpressured reliable frames stay queued');
  assert.equal(reliable.bufferedAmountLowThreshold, 64);
  assert.deepEqual(reliable.messages, []);
  heap.set([0, 73], 128);
  assert.equal(send(10, 128, 2, 3, 1), 1);
  assert.equal(send(10, 128, 2, 3, 0), 1);
  reliable.blocked = false;
  reliable.onbufferedamountlow();
  assert.deepEqual(reliable.messages, [[1, 70, 71], [0, 72], [0, 73]]);
  assert.deepEqual(unreliable.messages, [[0, 73]]);

  unreliable.onmessage({ data: new Uint8Array([0, 74]).buffer });
  assert.deepEqual(received, [[10, 0, 0, 74]]);
  unreliable.onclose();
  assert.equal(state(10), 4);
  assert.deepEqual(closed, [10]);

  begin(11, 0);
  close(10);
  assert.equal(state(10), 0);
  assert.equal(state(11), 1);
  reliable.onmessage({ data: new Uint8Array([0, 75]).buffer });
  assert.deepEqual(received, [[10, 0, 0, 74]]);
  await tick();
  peers[1].finishGathering();
  put('bad', 64, 10);
  setAnswer(11, 64);
  await tick();
  assert.equal(state(11), 4);
  assert.deepEqual(closed, [10, 11]);
  close(11);
  assert.equal(state(11), 0);
}

run().catch(err => {
  console.error(err);
  process.exitCode = 1;
});
