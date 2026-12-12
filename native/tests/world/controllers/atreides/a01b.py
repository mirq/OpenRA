CFG = dict(
    map='01b', tag='atreides-01b', player='Atreides', enemies=['Harkonnen'], difficulty='easy',
    header=['Atreides 01b easy win (genbase.py): concrete, wind trap, refinery, silo placed by trial around the construction yard;',
            'the initial infantry and trikes (and the reinforcements) attack-move on the nearest Harkonnen actor every 200 ticks;',
            'the harvester fills the storage until the harvest goal (2500) is reached.'],
    builds=[('concretea', (13, 10)), ('wind_trap', (9, 7)), ('refinery', (15, 9)), ('silo', (13, 10))],
    units=[], attack_from=100, attack_every=200, max_ticks=9000,
)
