var __defProp = Object.defineProperty;
var __name = (target, value) => __defProp(target, "name", { value, configurable: true });

// src/worker.js
var GameRoom = class {
    constructor(state, env) {
        this.state = state;
        this.clients = /* @__PURE__ */ new Map();
    }
    async fetch(request) {
        const url = new URL(request.url);
        if (url.pathname === "/ws") {
            const pair = new WebSocketPair();
            const [client, server] = [pair[0], pair[1]];
            this.state.acceptWebSocket(server);
            this.webSocketOpen(server);
            return new Response(null, { status: 101, webSocket: client });
        }
        const count = this.clients.size;
        return new Response(
            `Skyrim Online Ghost Server | Players online: ${count}`,
            { status: 200 }
        );
    }
    // =========================================================
    // On connect: assign playerID and send HandshakeACK
    // =========================================================
    webSocketOpen(ws) {
        const id = Math.floor(Math.random() * 4294967280) + 1;
        this.clients.set(ws, { id, playerName: "", state: null });
        console.log(`[+] Player ${id} connected. Total: ${this.clients.size}`);
        const ack = new Uint8Array(5);
        ack[0] = 2;
        new DataView(ack.buffer).setUint32(1, id, true);
        ws.send(ack);
    }
    // =========================================================
    // Message received
    // =========================================================
    webSocketMessage(ws, message) {
        const buf = new Uint8Array(message instanceof ArrayBuffer ? message : message);
        if (buf.length === 0)
            return;
        const type = buf[0];
        if (type === 1) {
            if (buf.length < 95) {
                console.warn(`[!] PositionPacket too short: ${buf.length} bytes`);
                return;
            }
            this.handlePositionUpdate(ws, buf);
        } else if (type === 2) {
            if (buf.length >= 37) {
                this.handleHandshake(ws, buf);
            }
        } else if (type === 3) {
            this.handleDisconnect(ws);
        } else {
            console.warn(`[!] Unknown packet type: 0x${type.toString(16)}`);
        }
    }
    // =========================================================
    // Disconnect
    // =========================================================
    webSocketClose(ws) {
        this.handleDisconnect(ws);
    }
    webSocketError(ws, error) {
        console.error(`[!] WebSocket error: ${error}`);
        this.handleDisconnect(ws);
    }
    // =========================================================
    // Handle Handshake
    // =========================================================
    handleHandshake(ws, buf) {
        const client = this.clients.get(ws);
        if (!client)
            return;
        const nameBuf = new Uint8Array(buf.buffer, 5, 32);
        const playerName = new TextDecoder().decode(nameBuf).replace(/\0/g, "").trim();
        client.playerName = playerName || `Player_${client.id}`;
        console.log(`[Handshake] Player ${client.id} = "${client.playerName}"`);
        this.broadcastMetadata(ws, client);
    }
    // =========================================================
    // Handle PositionUpdate (95-byte PositionPacket)
    // =========================================================
    handlePositionUpdate(ws, buf) {
        const client = this.clients.get(ws);
        if (!client)
            return;
        const view = new DataView(buf.buffer);
        const state = {
            playerID: client.id,
            // Use server-assigned ID (overwrites client's 0)
            x: view.getFloat32(5, true),
            y: view.getFloat32(9, true),
            z: view.getFloat32(13, true),
            rotZ: view.getFloat32(17, true),
            locationName: this.readCString(buf, 21, 64),
            // char[64] at offset 21
            // timestamp is offset 85 (uint64) - read as BigInt in JS
            timestamp: view.getBigUint64(85, true),
            flags: view.getUint8(93),
            weaponType: view.getUint8(94)
        };
        client.state = state;
        const outBuf = new Uint8Array(buf);
        new DataView(outBuf.buffer).setUint32(1, client.id, true);
        this.broadcastNearby(ws, state, outBuf);
    }
    // =========================================================
    // Disconnect logic
    // =========================================================
    handleDisconnect(ws) {
        const client = this.clients.get(ws);
        if (!client)
            return;
        console.log(`[-] Player ${client.id} (${client.playerName}) disconnected.`);
        const notify = new Uint8Array(5);
        notify[0] = 17;
        new DataView(notify.buffer).setUint32(1, client.id, true);
        for (const [otherWs] of this.clients) {
            if (otherWs !== ws) {
                try {
                    otherWs.send(notify);
                } catch (_) {
                }
            }
        }
        this.clients.delete(ws);
        console.log(`   Remaining players: ${this.clients.size}`);
    }
    // =========================================================
    // Broadcast Metadata (notify playerName)
    // PlayerMetadataPacket: type(1) + playerID(4) + name(32) = 37 bytes
    // =========================================================
    broadcastMetadata(senderWs, client) {
        const makeMetaPacket = /* @__PURE__ */ __name((id, name) => {
            const packet = new Uint8Array(37);
            packet[0] = 18;
            new DataView(packet.buffer).setUint32(1, id, true);
            const nameArr = new TextEncoder().encode(name);
            packet.set(nameArr.slice(0, 31), 5);
            return packet;
        }, "makeMetaPacket");
        const myMetaPacket = makeMetaPacket(client.id, client.playerName);
        for (const [otherWs, other] of this.clients) {
            if (otherWs === senderWs) {
                for (const [, ex] of this.clients) {
                    if (ex !== client && ex.playerName) {
                        try {
                            senderWs.send(makeMetaPacket(ex.id, ex.playerName));
                        } catch (_) {
                        }
                    }
                }
            } else {
                try {
                    otherWs.send(myMetaPacket);
                } catch (_) {
                }
            }
        }
    }
    // =========================================================
    // Broadcast Nearby
    // Send only to clients matching locationName (EditorID string)
    // =========================================================
    broadcastNearby(senderWs, senderState, rawBuf) {
        let sentCount = 0;
        for (const [otherWs, other] of this.clients) {
            if (otherWs === senderWs)
                continue;
            if (!other.state)
                continue;
            if (other.state.locationName !== senderState.locationName)
                continue;
            const dist = Math.hypot(
                other.state.x - senderState.x,
                other.state.y - senderState.y
            );
            if (dist > 8e3)
                continue;
            try {
                otherWs.send(rawBuf);
                sentCount++;
            } catch (_) {
            }
        }
    }
    // =========================================================
    // Read char[] as null-terminated string
    // =========================================================
    readCString(buf, offset, maxLen) {
        const slice = new Uint8Array(buf.buffer, offset, maxLen);
        let end = slice.indexOf(0);
        if (end === -1)
            end = maxLen;
        return new TextDecoder("utf-8").decode(slice.slice(0, end));
    }
};
__name(GameRoom, "GameRoom");
var worker_default = {
    async fetch(request, env) {
        const id = env.GAME_ROOM.idFromName("main");
        const obj = env.GAME_ROOM.get(id);
        return obj.fetch(request);
    }
};
export {
    GameRoom,
    worker_default as default
};
//# sourceMappingURL=worker.js.map
