/* Fixture for test-shader-syntax: a wait outside the allow-list must fail the guard. */

static void production(void)
{
	os_sleep_ms(1);
}
