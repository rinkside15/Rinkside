"""Checks for the username rules (namefilter.py): python -m unittest test_namefilter"""

import unittest

from namefilter import USERNAME_RE, name_problem, bad_word


class Format(unittest.TestCase):
    def test_refused(self):
        for name in ("ab", "a" * 16, "has space", " lead", "trail ", "tab\tname", "new\nline",
                     "name\n", "dash-name", "dot.name", "at@name", "excl!", "emoji\U0001F600",
                     "accént", "ｆｕｌｌ", "Ꭺlpha", "​zero", "123", "1_2_3", "___", "_lead",
                     "trail_", "two__under", "", None, 42):
            with self.subTest(name=name):
                self.assertIsNotNone(name_problem(name), repr(name))

    def test_accepted(self):
        for name in ("abc", "a" * 15, "Puck_Head", "Sid87", "x_1_y", "OV8", "a12", "Gretzky99"):
            with self.subTest(name=name):
                self.assertIsNone(name_problem(name), name)
                self.assertTrue(USERNAME_RE.fullmatch(name))


class Words(unittest.TestCase):
    def test_refused(self):
        for name in (
            # plain, capitals, hidden inside
            "fuck", "FUCK", "FuCkEr", "xXfuckXx", "bigdick", "BigDick69", "dick_lover", "iamacunt",
            "shithead", "bullshit", "Asshole", "dumbass", "jackass", "fatass", "nigger", "nigga",
            "faggot", "retarded", "whore", "slut", "porn", "penis", "pussy", "boobs", "tits",
            "hitler", "nazi", "kkk", "1488", "14_88", "rapist", "raping", "pedo", "kys", "sexy",
            "cumslut", "cocksucker", "ass", "assman", "bigass",
            # look-alike digits and letters
            "fuk", "fuq", "phuck", "fvck", "f4ck", "sh1t", "shlt", "5hit", "a55", "a5s",
            "d1ck", "c0ck", "n1gger", "n1gg4", "b1tch", "p0rn", "pr0n", "cvnt",
            "p3nis", "c0cksucker", "fa66ot", "azz", "b00bs", "t1ts", "seggs", "secks", "shyt",
            # padding, repeats
            "f_u_c_k", "f_uck", "fu_ck", "f2u3c4k", "fuuuuck", "ffuucckk", "shiiiit", "assss",
            "d_i_c_k", "n_i_g_g_e_r", "c_u_n_t", "p_o_r_n",
            # backwards
            "kcuf", "tihs", "reggin", "tnuc", "hctib",
            # allowed word glued to a bad one
            "classdick", "Dicksonfuck", "passcunt", "Hancockass",
            # split by _ or capitals, but only into its own letters
            "a_s_s", "aSs", "AsS", "big_a_s_s", "BigAss", "fu_ck_er", "FuCk", "fUcK", "XfuCkY",
            "Xx_D_i_C_k_xX", "dumb_ass", "sPeRm", "k_y_s",
        ):
            with self.subTest(name=name):
                self.assertIsNotNone(bad_word(name), name)
                self.assertIsNotNone(name_problem(name), name)

    def test_accepted(self):
        for name in (
            "Puck_Head", "Gretzky99", "Sidney87", "Ovechkin8", "class_act", "Classic", "Glass",
            "Grasshopper", "Bassett", "Cassidy", "Assist_King", "Assassin", "Passion", "Compass",
            "Massive", "Embarrass", "Ambassador", "Kassian", "Larsen", "Larsson", "Arsenal",
            "Dickson", "Dickinson", "Hancock", "Babcock", "Cockburn", "Peacock", "Hitchcock",
            "Scunthorpe", "Penistone", "Matsushita", "Analyst", "Canal", "Cucumber", "Document",
            "Cumming", "Grape", "Scraping", "Therapist", "Essex", "Sexton", "Spicy", "Raccoon",
            "Tycoon", "Japan", "Title", "Titan", "Petit", "Attitude", "Stitch", "Shoe", "Phoenix",
            "Simpson", "Benedikt", "Torpedo", "Speedo", "Higgins", "Tulsa", "Wagging", "Thorny", "Montenegro",
            "Semenko", "Semenov", "Titov", "Jazz", "Computation", "Skyscraper", "Pakistan",
            "Hockey", "Goalie", "Slapshot", "Zamboni", "Hattrick", "Rinkside_Fan", "Puckster",
            "Lukas_Strnad", "DylanAllie", "Elias_Schneider", "JesperMattila", "Nolan_Allan",
            "TristanAllard", "KasperMarco", "Thomas_Zocco",
            "Bobby_Orr", "Lemieux66", "Crosby87", "Mario_66", "Habs_Fan", "LeafsNation", "Oilers97",
        ):
            with self.subTest(name=name):
                self.assertIsNone(bad_word(name), (name, bad_word(name)))


if __name__ == "__main__":
    unittest.main()
