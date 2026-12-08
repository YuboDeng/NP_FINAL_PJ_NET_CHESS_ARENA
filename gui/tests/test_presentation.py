import pathlib
import sys
import unittest
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]))
from presentation import (board_squares,START_FEN,room_policy,member_name,
                          game_result,time_label,score_label,white_share,as_values)

class PresentationTests(unittest.TestCase):
    def test_board(self):
        b=board_squares(START_FEN)
        self.assertEqual(len(b),32)
        self.assertEqual(b["e1"],"K")
        self.assertEqual(b["e8"],"k")
        self.assertEqual(board_squares("bad"),{})
    def test_casual_controls(self):
        r={"mode":"casual","owner":0,"players":[],"waiting_queue":[],"current_game":None}
        p=room_policy(r,0)
        self.assertTrue(p["take_seat"]);self.assertFalse(p["set_ready"])
        r["players"]=[{"pid":0,"ready":True}]
        p=room_policy(r,0)
        self.assertTrue(p["ready"]);self.assertTrue(p["set_ready"]);self.assertFalse(p["take_seat"])
        r["current_game"]=0
        p=room_policy(r,0)
        self.assertFalse(p["set_ready"]);self.assertFalse(p["settings"]);self.assertTrue(p["leave_seat"])
    def test_queue_and_owner(self):
        r={"mode":"arena","owner":0,"players":[],"waiting_queue":[1],"current_game":0}
        self.assertTrue(room_policy(r,1)["leave_queue"])
        self.assertFalse(room_policy(r,1)["join_queue"])
        self.assertTrue(room_policy(r,2)["join_queue"])
        self.assertFalse(room_policy(r,0)["settings"])
        r.update(mode="manual",current_game=None)
        self.assertTrue(room_policy(r,0)["assign_players"])
        self.assertFalse(room_policy(r,1)["assign_players"])
    def test_result_and_clock(self):
        g={"white":0,"black":1,"settings":{"minutes":3},"white_turn":True,
           "white_time":180000,"black_time":180000,"result":None}
        self.assertEqual(time_label(g,True,5),"02:55")
        self.assertEqual(time_label(g,False,5),"03:00")
        g["result"]={"outcome":"white_win","reason":"resignation"}
        self.assertEqual(game_result(g,0),"You won! · Resignation")
        self.assertEqual(game_result(g,2),"White wins · Resignation")
        self.assertEqual(time_label(g,True,100),"03:00")
    def test_names_and_score(self):
        self.assertEqual(member_name({"members":[{"pid":0,"username":"Alice"}]},0),"Alice")
        self.assertEqual(member_name({},None),"Stockfish")
        self.assertEqual(score_label({"type":"cp","value":125,"bound":"exact"}),"+1.25 (White)")
        self.assertGreater(white_share({"type":"cp","value":125}),.5)
        self.assertEqual(as_values([[0,{"job_id":0}]]),[{"job_id":0}])

if __name__=="__main__":unittest.main()
