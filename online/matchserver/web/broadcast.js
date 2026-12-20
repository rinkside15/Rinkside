/** Receive one video-only WHEP session. No camera, mic, STUN or TURN requests.
 * The proxy is only for SDP. Media goes directly to the observer's WebRTC port.
 */
export function receive(video, id, onFrame, onFailure) {
  const url = "/broadcast/game-" + id + "/whep";
  const abort = new AbortController();
  const { signal } = abort;
  let pc, resource, timer, lastTime = -1;
  let deadline = performance.now() + 14000;
  function stop() {
    if (signal.aborted) return;
    abort.abort();
    clearInterval(timer);
    pc?.close();
    video.srcObject = null;
    if (resource)
      fetch(resource, {method:"DELETE", credentials:"omit", keepalive:true}).catch(()=>{});
  }
  function fail() {
    if (signal.aborted) return;
    stop();
    onFailure();
  }
  async function connect() {
    if (!/^[0-9]{1,20}$/.test(id)) throw Error("Invalid game");
    pc = new RTCPeerConnection({iceServers:[]});
    pc.addTransceiver("video", {direction:"recvonly"});
    pc.onconnectionstatechange = () => {
      if (pc.connectionState === "failed") fail();
    };
    pc.ontrack = ({track}) => {
      if (signal.aborted) return;
      track.onended = fail;
      video.srcObject = new MediaStream([track]);
      video.play().catch(fail);
    };
    await pc.setLocalDescription(await pc.createOffer());
    // Send a complete offer, including host candidates, without trickle PATCH.
    if (pc.iceGatheringState !== "complete") {
      await new Promise((resolve,reject)=>{
        pc.onicegatheringstatechange = () => {
          if (pc.iceGatheringState === "complete") resolve();
        };
        signal.addEventListener("abort",reject,{once:true});
      });
    }
    const response = await fetch(url, {
      method:"POST", headers:{"Content-Type":"application/sdp"},
      body:pc.localDescription.sdp, signal, credentials:"omit", redirect:"error"
    });
    if (response.status !== 201) throw Error("No broadcast");
    // MediaMTX returns the session under /game-N/whep/<uuid>. Keep DELETE
    // on our origin even when Location refers to the private proxy address.
    const token = response.headers.get("Location")?.split("?")[0].split("/").pop();
    if (token && /^[a-f0-9-]{32,36}$/i.test(token)) resource = url + "/" + token;
    await pc.setRemoteDescription({type:"answer", sdp:await response.text()});
  }
  let shown = false;
  timer = setInterval(()=>{
    const now = performance.now();
    const progress = video.getVideoPlaybackQuality?.().totalVideoFrames ?? video.currentTime;
    if (video.readyState >= 2 && video.videoWidth && progress > lastTime) {
      lastTime = progress;
      deadline = now + 4000;
      if (!shown) { shown = true; onFrame(); }
    }
    if (now > deadline) fail();
  }, 250);
  connect().catch(fail);
  return stop;
}
