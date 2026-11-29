"""Smoke tests for the VM-friendly WebSocket adapter."""

import asyncio
import json
import unittest

from .backend import MorrisBackend
from .websocket_server import MorrisWebSocketServer, build_backend


class FakeWebSocket:
    remote_address = ("test", 0)

    def __init__(self, messages):
        self.messages = messages
        self.sent = []

    def __aiter__(self):
        return self

    async def __anext__(self):
        if self.messages:
            return self.messages.pop(0)
        await asyncio.sleep(0.01)
        raise StopAsyncIteration

    async def send(self, message):
        self.sent.append(json.loads(message))


class WebSocketServerTests(unittest.TestCase):
    def test_simulation_transport_is_default_and_serial_is_lazy(self):
        backend = build_backend()
        self.assertIsInstance(backend, MorrisBackend)
        self.assertEqual(backend.transport.__class__.__name__, "SimulationTransport")

    def test_handler_accepts_ping_and_sends_ack(self):
        websocket = FakeWebSocket([json.dumps({"type": "ping"})])
        asyncio.run(MorrisWebSocketServer().handler(websocket))

        event_types = [event["type"] for event in websocket.sent]
        self.assertIn("hello_ack", event_types)
        self.assertIn("game_state", event_types)
        self.assertIn("pong", event_types)

    def test_pva_triggers_ai_after_each_human_move(self):
        server = MorrisWebSocketServer()
        events = []
        server.backend.subscribe(events.append)

        server._handle_action({"type": "join_game", "mode": "pva", "player_team": 1, "first_player": 1})
        server._handle_action({"type": "select_move", "player": 1, "robot_id": 1, "from_node": None, "to_node": 0})
        server._handle_action({"type": "select_move", "player": 1, "robot_id": 2, "from_node": None, "to_node": 1})

        ai_decisions = [event for event in events if event["type"] == "ai_decision"]
        self.assertEqual(len(ai_decisions), 2)
        self.assertEqual(sum(cell is not None for cell in server.backend.state.board), 4)

    def test_team_color_requires_hardware_and_reports_robot_results(self):
        class FakeLedTransport:
            def __init__(self):
                self.robots = []

            def set_led(self, robot_id, r, g, b, brightness):
                self.robots.append((robot_id, r, g, b, brightness))
                return True

        transport = FakeLedTransport()
        server = MorrisWebSocketServer(backend=MorrisBackend(transport=transport))
        events = []
        server.backend.subscribe(events.append)

        server._handle_action({"type": "set_team_color", "team": 1, "r": 12, "g": 34, "b": 56})

        self.assertEqual([entry[0] for entry in transport.robots], [1, 2, 3])
        result = next(event for event in events if event["type"] == "team_color_applied")
        self.assertEqual(result["applied_robots"], [1, 2, 3])
        self.assertEqual(result["failed_robots"], [])

        sim_server = MorrisWebSocketServer()
        sim_events = []
        sim_server.backend.subscribe(sim_events.append)
        sim_server._handle_action({"type": "set_team_color", "team": 2, "r": 1, "g": 2, "b": 3})
        sim_result = next(event for event in sim_events if event["type"] == "team_color_applied")
        self.assertEqual(sim_result["applied_robots"], [])
        self.assertEqual(sim_result["failed_robots"], [4, 5, 6])


if __name__ == "__main__":
    unittest.main()