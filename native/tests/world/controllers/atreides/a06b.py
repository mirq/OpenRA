CFG = dict(
    map='06b', tag='atreides-06b', player='Atreides', enemies=['Ordos', 'OrdosSmall', 'Smugglers', 'Mercenaries'], difficulty='easy',
    header=['Atreides 06b easy win (genbase.py): wind traps, refinery, barracks, light and heavy factory placed by trial around the',
            'construction yard; combat tanks; the army stages at the base, defends it (policy()), then attack-moves on the enemy',
            'actor nearest to its centre until every Ordos actor (and the starport) is gone.'],
    build_start=10, park=(70, 36),
    builds=['wind_trap', 'refinery', 'wind_trap', 'barracks', 'light_factory', 'wind_trap', 'heavy_factory', 'wind_trap', 'refinery',
            'wind_trap', 'wind_trap', 'refinery', 'wind_trap', 'refinery', 'wind_trap'],
    units=[(1800, 'trooper', 10), (3700, 'upgrade.heavy', 1)] + [(3710 + i, 'siege_tank' if i % 2 == 0 else 'combat_tank_a', 4) for i in range(24)] + [(6710, 'harvester', 2)],
    policy=True, stage=(72, 31), attack_size=40, attack_from=30000, wave=24, defend_radius=14, direct=7, attack_every=400, max_ticks=70000,
)
