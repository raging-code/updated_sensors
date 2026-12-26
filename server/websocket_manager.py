import json
from typing import Set, Optional
import logging
import asyncio

logger = logging.getLogger(__name__)

# Tracks the single ESP32 connection and all open dashboards
class WSManager:
    def __init__(self):
        self.esp32: Optional = None
        self.web_clients: Set = set()
        self.esp32_connected = False
        self.last_heartbeat = 0
    
    # Sends a message to every dashboard and drops dead connections
    async def broadcast(self, message: dict):
        if not self.web_clients:
            return
        disconnected = set()
        for client in self.web_clients:
            try:
                await client.send_json(message)
            except Exception as e:
                logger.warning(f"Failed to send to web client: {e}")
                disconnected.add(client)
        for client in disconnected:
            self.web_clients.remove(client)
    
    # Returns False if the ESP32 is offline or the send fails
    async def send_to_esp32(self, message: str) -> bool:
        """Send a command to ESP32"""
        if self.esp32 is not None and self.esp32_connected:
            try:

                if isinstance(message, dict):
                    message = json.dumps(message)
                await self.esp32.send_text(message)
                logger.info(f"📤 Sent to ESP32: {message}")
                return True
            except Exception as e:
                logger.error(f"Failed to send to ESP32: {e}")
                self.esp32_connected = False
                self.esp32 = None
                return False
        else:
            logger.warning(f"⚠️ Cannot send to ESP32: Not connected (connected={self.esp32_connected}, esp32={self.esp32 is not None})")

            await self.broadcast({
                'type': 'esp32_status',
                'connected': False
            })
            return False
    
    async def cancel_test(self) -> bool:
        """Send cancel command to ESP32"""
        if self.esp32 and self.esp32_connected:
            try:
                await self.esp32.send_text("CANCEL_TEST")
                logger.info("📤 Sent CANCEL_TEST to ESP32")
                return True
            except Exception as e:
                logger.error(f"Failed to send cancel to ESP32: {e}")
                return False
        else:
            logger.warning("⚠️ Cannot send cancel: ESP32 not connected")
            return False
    
    # Registers a dashboard and tells it whether the ESP32 is online
    def add_web(self, ws):
        self.web_clients.add(ws)
        logger.debug(f"Web client added. Total: {len(self.web_clients)}")

        asyncio.create_task(self.send_esp32_status(ws))
    
    async def send_esp32_status(self, ws):
        """Send current ESP32 connection status to a specific web client"""
        try:
            await ws.send_json({
                'type': 'esp32_status',
                'connected': self.esp32_connected and self.esp32 is not None
            })
        except:
            pass
    
    def remove_web(self, ws):
        self.web_clients.discard(ws)
        logger.debug(f"Web client removed. Total: {len(self.web_clients)}")
    
    # Called when the ESP32 connects
    def set_esp32(self, ws):
        self.esp32 = ws
        self.esp32_connected = True
        logger.info("✅ ESP32 connection set")

        asyncio.create_task(self.broadcast({
            'type': 'esp32_status',
            'connected': True
        }))
    
    # Called when the ESP32 disconnects
    def clear_esp32(self):
        self.esp32 = None
        self.esp32_connected = False
        logger.info("❌ ESP32 connection cleared")

        asyncio.create_task(self.broadcast({
            'type': 'esp32_status',
            'connected': False
        }))

manager = WSManager()