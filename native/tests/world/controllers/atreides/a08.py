CFG = dict(
    map='08', tag='atreides-08', player='Atreides', enemies=['Ordos', 'OrdosSmall', 'Harkonnen'], difficulty='easy',
    header=['Atreides 08 easy win (genbase.py): the mcv deploys, wind traps, refineries, barracks, light and heavy factory placed by',
            'trial around the construction yard; combat tanks; the army stages at the base, defends it (policy()), then',
            'attack-moves on the enemy actor nearest to its centre until the Ordos and Harkonnen are gone.'],
    pre=[(5, 'Actor16 Move 90 14'), (600, 'Actor16 DeployTransform')],
    build_start=620, cy_wait=700,
    builds=['wind_trap', 'refinery', 'wind_trap', 'barracks', 'light_factory', 'wind_trap', 'heavy_factory', 'wind_trap', 'refinery',
            'wind_trap', 'wind_trap', 'refinery', 'wind_trap', 'refinery', 'wind_trap'],
    units=[(2500, 'trooper', 10), (4300, 'upgrade.heavy', 1)] + [(4310 + i, 'siege_tank' if i % 2 == 0 else 'combat_tank_a', 4) for i in range(24)] + [(7310, 'harvester', 2)],
    policy=True, stage_off=(3, 4), attack_size=40, attack_from=30000, wave=24, defend_radius=14, direct=7, attack_every=400, max_ticks=80000,
)
