mergeInto(LibraryManager.library, {
  $perlinNNPeer: function (id) {
    var nn = globalThis.__perlinNN;
    return nn && nn.id === (id >>> 0) ? nn : null;
  },

  perlin_nn_js_begin__proxy: 'sync',
  perlin_nn_js_begin__sig: 'vip',
  perlin_nn_js_begin: function (id, iceServersPtr) {
    var servers = iceServersPtr ? UTF8ToString(iceServersPtr) : '';
    var previous = globalThis.__perlinNN;
    var nn = { id: id >>> 0, state: 1, error: '', offer: '', pc: null, pendingReliable: [] };
    globalThis.__perlinNN = nn;
    if (previous && previous.pc) previous.pc.close();

    nn.fail = function (message) {
      if (globalThis.__perlinNN !== nn || nn.state === 4) return;
      nn.error = String(message);
      nn.state = 4;
      nn.pendingReliable.length = 0;
      Module['_perlin_nn_on_closed'](nn.id);
    };

    function deliver(isReliable, data) {
      if (globalThis.__perlinNN !== nn || nn.state === 4 || !(data instanceof ArrayBuffer)) return;
      var bytes = new Uint8Array(data);
      if (!bytes.length) return;
      var ptr = Module['_malloc'](bytes.length);
      if (!ptr) {
        nn.fail('could not allocate a data channel message');
        return;
      }
      try {
        HEAPU8.set(bytes, ptr);
        Module['_perlin_nn_on_message'](nn.id, ptr, bytes.length, isReliable ? 1 : 0);
      } finally {
        Module['_free'](ptr);
      }
    }

    try {
      var urls = servers.split(',').map(function (s) { return s.trim(); }).filter(Boolean);
      var pc = new RTCPeerConnection({ iceServers: urls.length ? [{ urls: urls }] : [] });
      nn.pc = pc;
      nn.reliable = pc.createDataChannel('ReliableDataChannel');
      nn.unreliable = pc.createDataChannel('UnreliableDataChannel', { ordered: false, maxRetransmits: 0 });

      function wire(channel, reliable) {
        channel.binaryType = 'arraybuffer';
        channel.onopen = function () {
          if (globalThis.__perlinNN === nn && nn.state === 2 &&
              nn.reliable.readyState === 'open' && nn.unreliable.readyState === 'open') nn.state = 3;
        };
        channel.onclose = function () { nn.fail(channel.label + ' closed'); };
        channel.onerror = function (e) { nn.fail(e.error || channel.label + ' failed'); };
        channel.onmessage = function (e) { deliver(reliable, e.data); };
      }
      wire(nn.reliable, true);
      wire(nn.unreliable, false);
      nn.flushReliable = function () {
        if (globalThis.__perlinNN !== nn || nn.state !== 3) return false;
        var channel = nn.reliable;
        var sent = 0;
        try {
          for (; sent < nn.pendingReliable.length; ++sent) channel.send(nn.pendingReliable[sent]);
        } catch (e) {
          if (e.name !== 'OperationError' || !channel.bufferedAmount) {
            nn.fail('data channel send: ' + e);
            return false;
          }
          channel.bufferedAmountLowThreshold = Math.floor(channel.bufferedAmount / 2);
        }
        nn.pendingReliable.splice(0, sent);
        return true;
      };
      nn.reliable.onbufferedamountlow = nn.flushReliable;
      pc.onconnectionstatechange = function () {
        if (pc.connectionState === 'failed' || pc.connectionState === 'closed')
          nn.fail('peer connection ' + pc.connectionState);
      };

      function publishOffer() {
        if (globalThis.__perlinNN !== nn || nn.state !== 1 || pc.iceGatheringState !== 'complete') return;
        var desc = pc.localDescription;
        if (!desc || !desc.sdp) { nn.fail('no local description'); return; }
        nn.offer = desc.sdp;
        nn.state = 2;
      }
      pc.onicegatheringstatechange = publishOffer;
      pc.createOffer().then(function (offer) {
        if (globalThis.__perlinNN === nn) return pc.setLocalDescription(offer);
      }).then(publishOffer).catch(function (e) { nn.fail('createOffer: ' + e); });
    } catch (e) {
      nn.fail(e);
    }
  },

  perlin_nn_js_state__deps: ['$perlinNNPeer'],
  perlin_nn_js_state__proxy: 'sync',
  perlin_nn_js_state__sig: 'ii',
  perlin_nn_js_state: function (id) {
    var nn = perlinNNPeer(id);
    return nn ? nn.state : 0;
  },

  perlin_nn_js_offer__deps: ['$perlinNNPeer'],
  perlin_nn_js_offer__proxy: 'sync',
  perlin_nn_js_offer__sig: 'iipi',
  perlin_nn_js_offer: function (id, out, capacity) {
    var nn = perlinNNPeer(id);
    if (!nn) return 0;
    return out ? stringToUTF8(nn.offer, out, capacity) : lengthBytesUTF8(nn.offer);
  },

  perlin_nn_js_error__deps: ['$perlinNNPeer'],
  perlin_nn_js_error__proxy: 'sync',
  perlin_nn_js_error__sig: 'iipi',
  perlin_nn_js_error: function (id, out, capacity) {
    var nn = perlinNNPeer(id);
    return nn ? stringToUTF8(nn.error, out, capacity) : 0;
  },

  perlin_nn_js_set_answer__deps: ['$perlinNNPeer'],
  perlin_nn_js_set_answer__proxy: 'sync',
  perlin_nn_js_set_answer__sig: 'vip',
  perlin_nn_js_set_answer: function (id, sdpPtr) {
    var nn = perlinNNPeer(id);
    if (!nn || nn.state !== 2) return;
    var sdp = UTF8ToString(sdpPtr);
    nn.pc.setRemoteDescription({ type: 'answer', sdp: sdp }).catch(function (e) {
      nn.fail('setRemoteDescription: ' + e);
    });
  },

  perlin_nn_js_message_limit__deps: ['$perlinNNPeer'],
  perlin_nn_js_message_limit__proxy: 'sync',
  perlin_nn_js_message_limit__sig: 'ii',
  perlin_nn_js_message_limit: function (id) {
    var nn = perlinNNPeer(id);
    if (!nn || nn.state !== 3 || !nn.pc.sctp) return 0;
    return Math.min(nn.pc.sctp.maxMessageSize, 2147483647);
  },

  perlin_nn_js_send__deps: ['$perlinNNPeer'],
  perlin_nn_js_send__proxy: 'sync',
  perlin_nn_js_send__sig: 'iipiii',
  perlin_nn_js_send: function (id, ptr, size, frameLimit, reliable) {
    var nn = perlinNNPeer(id);
    if (!nn || nn.state !== 3) return 0;
    var channel = reliable ? nn.reliable : nn.unreliable;
    if (channel.readyState !== 'open') return 0;
    if (reliable) {
      for (var offset = 0; offset < size; offset += frameLimit)
        nn.pendingReliable.push(HEAPU8.slice(ptr + offset, ptr + Math.min(offset + frameLimit, size)));
      return nn.flushReliable() ? 1 : 0;
    }
    try {
      channel.send(HEAPU8.slice(ptr, ptr + size));
      return 1;
    } catch (e) {
      return 0;
    }
  },

  perlin_nn_js_close__deps: ['$perlinNNPeer'],
  perlin_nn_js_close__proxy: 'sync',
  perlin_nn_js_close__sig: 'vi',
  perlin_nn_js_close: function (id) {
    var nn = perlinNNPeer(id);
    if (!nn) return;
    globalThis.__perlinNN = null;
    if (nn.pc) nn.pc.close();
  }
});
